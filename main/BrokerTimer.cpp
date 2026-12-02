#include "BrokerTimer.h"
#include "BrokerConf.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "esp_http_client.h"
#include "cJSON.h"
#include <fstream>
#include <sstream>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <sys/stat.h>
#include <cstdlib>

static const char *TAG = "BrokerTimer";

std::atomic<bool> BrokerTimer::wifi_actualed{false};

BrokerTimer::BrokerTimer() {
    apply_timezone();
    load_time();
    load_sunrise(); // Restore the sunrise/sunset cache at startup
    check_timer();
}

// ======== HTTP UTILITIES ========

esp_err_t _http_event_handler(esp_http_client_event_t *evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA) {
        std::string* response = (std::string*)evt->user_data;
        response->append((char*)evt->data, evt->data_len);
    }
    return ESP_OK;
}

std::string BrokerTimer::http_get_request(const std::string& url) {
    std::string response_buffer;
    esp_http_client_config_t config = {};
    config.url = url.c_str();
    config.event_handler = _http_event_handler;
    config.user_data = &response_buffer;
    config.timeout_ms = 5000;
    config.disable_auto_redirect = true; // Guard against redirects into HTTPS

    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_err_t err = esp_http_client_perform(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP GET request failed: %s", esp_err_to_name(err));
        response_buffer.clear();
    } else {
        int status = esp_http_client_get_status_code(client);
        if (status != 200) {
            ESP_LOGW(TAG, "HTTP GET unexpected status: %d", status);
            response_buffer.clear();
        }
    }
    esp_http_client_cleanup(client);
    return response_buffer;
}

// ======== TIME AND SYNCHRONIZATION ========

time_t BrokerTimer::save_time() {
    time_t now;
    time(&now);
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);

    if (timeinfo.tm_year + 1900 > 2020) {
        std::ofstream file("/db/timer.tmp");
        if (file.is_open()) {
            file << now;
            file.close();
            rename("/db/timer.tmp", "/db/timer");
            ESP_LOGD(TAG, "Save time: %ld", (long)now);
        } else {
            ESP_LOGE(TAG, "Error saving time");
        }
        return now;
    }
    return 0;
}

time_t BrokerTimer::load_time() {
    time_t itime = 0;
    std::ifstream file("/db/timer");
    if (file.is_open()) {
        file >> itime;
        file.close();
    }

    if (itime > 0) {
        struct timeval tv = { .tv_sec = itime, .tv_usec = 0 };
        settimeofday(&tv, NULL);
        ESP_LOGD(TAG, "Load time: %ld", (long)itime);
    }
    return itime;
}

// Spawn a one-shot background task that syncs the clock via SNTP.
// Returns immediately; is_syncing guards against concurrent runs.
bool BrokerTimer::sync_time() {
    if (is_syncing.exchange(true)) {
        return true;
    }

    // 4096 bytes is enough for SNTP + plain HTTP + cJSON
    xTaskCreate([](void* arg) {
        BrokerTimer* self = static_cast<BrokerTimer*>(arg);

        // Make sure the STA link is up before talking to the NTP server
        if (!wifi_actualed.load()) {
            self->launch_wifi();
            int wifi_wait = 0;
            while (!wifi_actualed.load() && wifi_wait++ < 15) {
                vTaskDelay(pdMS_TO_TICKS(500)); // Wait up to 7.5 seconds for an IP
            }
        }

        if (!wifi_actualed.load()) {
            ESP_LOGW(TAG, "Cannot sync time: router is unreachable");
            self->is_syncing = false;
            vTaskDelete(nullptr);
            return;
        }

        self->apply_timezone();

        if (esp_sntp_enabled()) {
            esp_sntp_stop();
        }

        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, TIME_HOST);
        esp_sntp_init();

        // Poll the SNTP status until the time is set or retries run out
        int retry = 0;
        const int retry_count = 10;
        while (esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_RESET && ++retry < retry_count) {
            ESP_LOGI(TAG, "Waiting for system time to be set... (%d/%d)", retry, retry_count);
            vTaskDelay(pdMS_TO_TICKS(2000));
        }

        struct tm timeinfo = self->get_curr_time();
        if (timeinfo.tm_year + 1900 > 2020) {
            self->time_actualed = true;
            self->save_time();
            ESP_LOGI(TAG, "Time synchronized: %02d.%02d.%04d %02d:%02d:%02d",
                     timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
                     timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

            // Refresh sunrise/sunset right after the date becomes valid
            if (!self->sunrise_actualed.load()) {
                self->sync_sunrise();
            }
        } else {
            ESP_LOGE(TAG, "Error syncing time");
            self->load_time();
        }

        self->is_syncing = false;
        vTaskDelete(nullptr);
    }, "sntp_sync", 4096, this, 3, nullptr);

    return true;
}

// ======== SUNRISE AND SUNSET ========

void BrokerTimer::save_sunrise() {
    std::ofstream file("/db/sunrize.tmp");
    if (file.is_open()) {
        file << sunrise << "\n" << sunset << "\n" << sunrise_updated.load() << "\n";
        file.close();
        rename("/db/sunrize.tmp", "/db/sunrize");
    } else {
        ESP_LOGE(TAG, "Error saving sunrize");
    }
}

void BrokerTimer::load_sunrise() {
    std::ifstream file("/db/sunrize");
    if (file.is_open()) {
        std::getline(file, sunrise);
        std::getline(file, sunset);

        std::string ts_str;
        if (std::getline(file, ts_str) && !ts_str.empty()) {
            char* endptr = nullptr;
            long long ts = std::strtoll(ts_str.c_str(), &endptr, 10);
            if (endptr != ts_str.c_str()) {
                sunrise_updated = static_cast<time_t>(ts);
            }
        }
        file.close();

        ESP_LOGD(TAG, "Loaded sunrise: %s, sunset: %s (updated: %ld)",
                 sunrise.c_str(), sunset.c_str(), (long)sunrise_updated.load());
    }
}

// Query sunrise-sunset.org for the configured coordinates and cache the result
bool BrokerTimer::sync_sunrise() {
    ESP_LOGD(TAG, "Sync sunrise");
    std::string url = std::string("http://api.sunrise-sunset.org/json?lat=") +
                      SUNRISE_LAT + "&lng=" + SUNRISE_LNG + "&formatted=0";
    std::string json_response = http_get_request(url);

    if (json_response.empty()) {
        ESP_LOGE(TAG, "Sunrise API request failed");
        return false;
    }

    cJSON *root = cJSON_Parse(json_response.c_str());
    if (root == NULL) return false;

    bool ok = false;
    cJSON *results = cJSON_GetObjectItem(root, "results");
    if (results) {
        cJSON *sunrise_json = cJSON_GetObjectItem(results, "sunrise");
        cJSON *sunset_json = cJSON_GetObjectItem(results, "sunset");

        if (cJSON_IsString(sunrise_json) && cJSON_IsString(sunset_json)) {
            struct tm curr = get_curr_time();
            int tz_offset = TIMEZONE + (curr.tm_isdst > 0 ? DST_OFFSET : 0);

            // Convert an ISO-8601 UTC time string to local "HH:MM"
            auto parse_utc_to_local = [tz_offset](const std::string& iso) -> std::string {
                size_t t_pos = iso.find('T');
                if (t_pos == std::string::npos || iso.size() < t_pos + 6) return "";
                int hour = std::stoi(iso.substr(t_pos + 1, 2));
                hour = ((hour + tz_offset) % 24 + 24) % 24;
                char buf[16];
                snprintf(buf, sizeof(buf), "%02d:%s", hour, iso.substr(t_pos + 4, 2).c_str());
                return std::string(buf);
            };

            std::string sr = parse_utc_to_local(sunrise_json->valuestring);
            std::string ss = parse_utc_to_local(sunset_json->valuestring);

            if (!sr.empty() && !ss.empty()) {
                sunrise = sr;
                sunset = ss;
                sunrise_updated = get_time_tz();
                save_sunrise();
                sunrise_actualed = true;
                ok = true;
                ESP_LOGI(TAG, "Sunrise: %s, Sunset: %s", sunrise.c_str(), sunset.c_str());
            }
        }
    }

    cJSON_Delete(root);
    return ok;
}

// ======== TIME UTILITIES ========

time_t BrokerTimer::get_time_tz() const {
    time_t now;
    time(&now);
    return now;
}

struct tm BrokerTimer::get_curr_time() const {
    time_t now = get_time_tz();
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);
    return timeinfo;
}

struct tm BrokerTimer::get_time_from_int(time_t value) const {
    struct tm timeinfo;
    localtime_r(&value, &timeinfo);
    return timeinfo;
}

void BrokerTimer::on_wifi_connected() {
    set_wifi_connected(true);
    if (!time_actualed.load() || !sunrise_actualed.load()) {
        sync_time();
    }
}

void BrokerTimer::launch_wifi() {
    if (wifi_actualed.load()) {
        return;
    }
    ESP_LOGI(TAG, "Attempting to connect STA to router...");
    esp_wifi_connect();
}

// ======== EVENT SCHEDULER ========

void BrokerTimer::check_timer() {
    struct tm curr_time = get_curr_time();
    int day = curr_time.tm_mday;
    int hour = curr_time.tm_hour;
    int minute = curr_time.tm_min;

    if (prev_day != day) {
        prev_day = day;
        every_day();
    }

    if (prev_hour != hour) {
        prev_hour = hour;
        every_hour();
    }

    if (prev_minute != minute) {
        if (minute % 10 == 1 || prev_minute == 60) {
            every_10_minute();
        }
        prev_minute = minute;
        every_minute();
    }
}

bool BrokerTimer::every_day() {
    ESP_LOGI(TAG, "* Every Day: scheduling daily sync");
    time_actualed = false;
    sunrise_actualed = false;
    sync_time();
    return true;
}

bool BrokerTimer::every_hour() {
    ESP_LOGD(TAG, "* Every Hour");
    if (!wifi_actualed.load()) {
        launch_wifi();
    } else if (!time_actualed.load() || !sunrise_actualed.load()) {
        // Retry if the router/internet was unavailable at midnight or at startup
        sync_time();
    }
    return true;
}

bool BrokerTimer::every_10_minute() {
    ESP_LOGD(TAG, "* Every 10 Minutes");
    return true;
}

bool BrokerTimer::every_minute() {
    ESP_LOGD(TAG, "* Every Minute");
    save_time();
    return true;
}

// Configure the POSIX TZ string; DST switches on the last Sunday of March/October
void BrokerTimer::apply_timezone() {
    char tz_str[64];
    int std_tz = TIMEZONE;

#if defined(DST_OFFSET) && (DST_OFFSET != 0)
    int dst_tz = TIMEZONE + DST_OFFSET;
    snprintf(tz_str, sizeof(tz_str), "UTC%+dUTC%+d,M3.5.0/3,M10.5.0/4", -std_tz, -dst_tz);
#else
    snprintf(tz_str, sizeof(tz_str), "UTC%+d", -std_tz);
#endif

    setenv("TZ", tz_str, 1);
    tzset();
    ESP_LOGI(TAG, "Timezone configured: %s", tz_str);
}

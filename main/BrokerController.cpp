#include "BrokerController.h"
#include "BrokerTimer.h"
#include "BrokerStat.h"
#include "BrokerConf.h"
#include "BrokerView.h"
#include "BrokerMigration.h"
#include "BrokerLog.h"

#include "esp_log.h"
#include <iostream>
#include <sstream>
#include <fstream>
#include <sys/stat.h>
#include <dirent.h>
#include "cJSON.h"       // JSON library bundled with ESP-IDF

// On startup: import migration files, ensure directories exist,
// reconcile /db with /backup and load persisted configs into brokList
BrokerController::BrokerController(BrokerTimer& timer, BrokerStat& stat)
    : brotime(timer), broker_stat(stat)
{
    BrokerMigration::run("/migration", "/db");
    check_dirs();
    sync_and_restore_backups();
    conf_to_brok_list_migrate();
}

void BrokerController::after_action() {
    brotime.check_timer();
    update_time();
}

void BrokerController::on_wifi_connected() {
    brotime.on_wifi_connected();
}

time_t BrokerController::to_local_timestamp(time_t utc_ts) const {
    if (utc_ts <= 0) return 0;

    struct tm timeinfo;
    localtime_r(&utc_ts, &timeinfo);

#ifdef DST_OFFSET
    int tz_offset = TIMEZONE + (timeinfo.tm_isdst > 0 ? DST_OFFSET : 0);
#else
    int tz_offset = TIMEZONE;
#endif

    return utc_ts + static_cast<time_t>(tz_offset) * 3600;
}

bool BrokerController::copy_file(const std::string& src_path, const std::string& dst_path) {
    std::ifstream src(src_path, std::ios::binary);
    if (!src.is_open()) return false;

    std::ofstream dst(dst_path, std::ios::binary);
    if (!dst.is_open()) return false;

    dst << src.rdbuf();
    bool ok = !src.bad() && !dst.bad();
    src.close();
    dst.close();

    if (!ok) {
        std::remove(dst_path.c_str());
    }
    return ok;
}

// Two-way reconciliation between /db and /backup performed at boot
void BrokerController::sync_and_restore_backups() {
    DIR *dir;
    struct dirent *entry;

    // 1. Restore into /db from /backup when the /db file is missing or empty
    if ((dir = opendir("/backup")) != NULL) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type != DT_REG || entry->d_name[0] == '.') continue;

            std::string fname = entry->d_name;
            if (!ends_with(fname, ".conf") && !ends_with(fname, ".stat")) continue;

            std::string db_path = "/db/" + fname;
            std::string bk_path = "/backup/" + fname;

            struct stat st = {0};
            if (stat(db_path.c_str(), &st) != 0 || st.st_size == 0) {
                if (copy_file(bk_path, db_path)) {
                    ESP_LOGW("BrokerController", "Restored %s from /backup", fname.c_str());
                }
            }
        }
        closedir(dir);
    }

    // 2. Mirror into /backup from /db when no backup exists yet (e.g. after /migration)
    if ((dir = opendir("/db")) != NULL) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type != DT_REG || entry->d_name[0] == '.') continue;

            std::string fname = entry->d_name;
            if (!ends_with(fname, ".conf") && !ends_with(fname, ".stat")) continue;

            std::string db_path = "/db/" + fname;
            std::string bk_path = "/backup/" + fname;

            struct stat st = {0};
            if (stat(bk_path.c_str(), &st) != 0 || st.st_size == 0) {
                if (copy_file(db_path, bk_path)) {
                    ESP_LOGI("BrokerController", "Created backup for %s", fname.c_str());
                }
            }
        }
        closedir(dir);
    }
}

// --- String helpers ---
std::vector<std::string> BrokerController::split(const std::string& str, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(str);
    while (std::getline(tokenStream, token, delimiter)) {
        if (!token.empty()) {
            tokens.push_back(token);
        }
    }
    return tokens;
}

bool BrokerController::ends_with(const std::string& str, const std::string& suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// --- Filesystem initialization ---
void BrokerController::check_dirs() {
    // mkdir works as usual in ESP-IDF once the filesystem is mounted
    struct stat st = {0};
    if (stat("/db", &st) == -1) {
        mkdir("/db", 0777);
    }
    if (stat("/backup", &st) == -1) {
        mkdir("/backup", 0777);
    }
}

// Register every persisted <device>.<sensor>.conf file in brokList at boot
void BrokerController::conf_to_brok_list_migrate() {
    DIR *dir;
    struct dirent *entry;
    if ((dir = opendir("/db")) != NULL) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type != DT_REG) continue;

            std::string fname = entry->d_name;
            if (ends_with(fname, ".conf")) {
                std::vector<std::string> part = split(fname, '.');
                if (part.size() >= 2) {
                    insert_to_brok_list(part[0], part[1]);
                }
            }
        }
        closedir(dir);
    }
}

void BrokerController::insert_to_brok_list(const std::string& device,
                                           const std::string& sensor,
                                           const std::string& value,
                                           time_t updated) {
    time_t ts = (updated > 0) ? updated : brotime.get_time_tz();
    brokList[device][sensor] = {value, ts};
}

// Refresh the virtual "broker" device entries: current date, sunrise and sunset
void BrokerController::update_time() {
    struct tm timeinfo = brotime.get_curr_time();
    char strftime_buf[64];
    snprintf(strftime_buf, sizeof(strftime_buf), "%02d.%02d.%04d",
             timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900);

    insert_to_brok_list("broker", "date", std::string(strftime_buf));

    if (!brotime.get_sunset().empty()) {
        insert_to_brok_list("broker", "sunset", brotime.get_sunset(), brotime.get_sunrise_updated());
    }
    if (!brotime.get_sunrise().empty()) {
        insert_to_brok_list("broker", "sunrise", brotime.get_sunrise(), brotime.get_sunrise_updated());
    }

}

// --- Plain request routing (TCP broker) ---
// Supported commands:
//   pub/<device>/<sensor>/<value>  — publish a value
//   ret[/<device>[/<sensor>]]      — retrieve values as JSON
std::string BrokerController::parse_broker_request(const std::string& path) {
    if (path.empty()) return "error:empty";

    std::vector<std::string> part = split(path, '/');
    int cnt = part.size();

    if (part[0] == "pub") {
        if (cnt < 4) return "error:paramcnt";

        ESP_LOGI("BrokerController", "PUB: %s/%s = %s", part[1].c_str(), part[2].c_str(), part[3].c_str());
        insert_to_brok_list(part[1], part[2], part[3]);
        broker_stat.insert(part[1], part[2], part[3], brotime.get_curr_time());
        if (on_publish) {
            on_publish(part[1], part[2], part[3]);
        }
        return "pub:ok";
    }
    else if (part[0] == "ret") {
        cJSON *root = cJSON_CreateObject(); // Build the JSON response object

        if (cnt == 1) {
            // Return the whole brokList
            for (const auto& dev_pair : brokList) {
                cJSON *dev_obj = cJSON_CreateObject();
                for (const auto& sen_pair : dev_pair.second) {
                    cJSON *sen_arr = cJSON_CreateArray();
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateString(sen_pair.second.value.c_str()));
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateNumber(static_cast<double>(to_local_timestamp(sen_pair.second.updated))));
                    cJSON_AddItemToObject(dev_obj, sen_pair.first.c_str(), sen_arr);
                }
                cJSON_AddItemToObject(root, dev_pair.first.c_str(), dev_obj);
            }
        }
        else if (cnt == 2) {
            // Return all sensors of a single device
            auto it = brokList.find(part[1]);
            if (it != brokList.end()) {
                for (const auto& sen_pair : it->second) {
                    cJSON *sen_arr = cJSON_CreateArray();
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateString(sen_pair.second.value.c_str()));
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateNumber(static_cast<double>(to_local_timestamp(sen_pair.second.updated))));
                    cJSON_AddItemToObject(root, sen_pair.first.c_str(), sen_arr);
                }
            }
        }
        else if (cnt == 3) {
            // Return a single sensor value
            auto dev_it = brokList.find(part[1]);
            if (dev_it != brokList.end()) {
                auto sen_it = dev_it->second.find(part[2]);
                if (sen_it != dev_it->second.end()) {
                    cJSON *sen_arr = cJSON_CreateArray();
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateString(sen_it->second.value.c_str()));
                    cJSON_AddItemToArray(sen_arr, cJSON_CreateNumber(static_cast<double>(to_local_timestamp(sen_it->second.updated))));
                    cJSON_AddItemToObject(root, part[2].c_str(), sen_arr);
                }
            }
        } else {
            cJSON_Delete(root);
            return "error:paramcnt";
        }

        char *json_str = cJSON_PrintUnformatted(root);
        std::string result(json_str);
        free(json_str);
        cJSON_Delete(root);
        return result;
    }

    return "error:type";
}

// --- HTTP request routing ---
// URL layout:
//   /                              — main page (POST with device/sensor/value adds a value)
//   /add                           — add-sensor form
//   /synchronize                   — manual NTP sync
//   /export, /export2              — TAR download of /db or /backup
//   /clear_log                     — clear the captured system log
//   /<file.css|js|ico|jpg>         — static assets from /web
//   /<device>                      — device page
//   /<device>/<sensor>             — chart (default period: minutes)
//   /<device>/<sensor>/edit        — sensor settings form (POST saves)
//   /<device>/<sensor>/delete      — remove a sensor
//   /<device>/<sensor>/<period>    — chart for a specific period
HttpResponse BrokerController::parse_http_request(const std::string& path, const std::unordered_map<std::string, std::string>& params) {
    update_time();

    HttpResponse response;
    response.code = 404;
    response.body = "Not found";

    // Strip the leading slash before splitting, if present
    std::string clean_path = path;
    if (!clean_path.empty() && clean_path[0] == '/') {
        clean_path = clean_path.substr(1);
    }

    std::vector<std::string> part = split(clean_path, '/');
    int cnt = part.size();

    // 1. Main page (or handling of add parameters)
    if (cnt == 0 || clean_path.empty()) {
        if (params.count("device") && params.count("sensor") && params.count("value")) {
            // Value submission: store, aggregate and notify subscribers
            insert_to_brok_list(params.at("device"), params.at("sensor"), params.at("value"));
            broker_stat.insert(params.at("device"), params.at("sensor"), params.at("value"), brotime.get_curr_time());
            if (on_publish) {
                on_publish(params.at("device"), params.at("sensor"), params.at("value"));
            }

            if (params.count("ajax")) {
                response.code = 200;
                response.body = "value added";
            } else {
                response.code = 303;
                response.location = "/";
            }
        } else {
            std::vector<Subscriber> subs;
            if (on_get_subscribers) {
                subs = on_get_subscribers();
            }
            response.code = 200;
            response.body = BrokerView::pageMain(brokList, subs);
        }
    }
    // 2. Add-sensor page
    else if (part[0] == "add") {
        std::string device = params.count("device") ? params.at("device") : "";
        response.code = 200;
        response.body = BrokerView::pageAddSensor(device);
    }
    // 3. Time synchronization
    /*else if (part[0] == "synchronize") {
        brotime.sync_time();
        response.code = 303;
        response.location = "/";
    } */
    // 3. Time synchronization (interstitial page with auto-redirect)
    else if (part[0] == "synchronize") {
        brotime.sync_time();
        response.code = 200;
        response.content_type = "text/html";
        response.body = R"(<!DOCTYPE html><html lang="en"><head><meta charset="UTF-8">
<meta http-equiv="refresh" content="4;url=/">
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="stylesheet" type="text/css" href="/style.css" />
<title>Syncing...</title></head><body>
<h1>Synchronizing time...</h1>
<p>Redirecting in 4 seconds. <a href="/">Go back now</a></p>
</body></html>)";
    }
    else if (part[0] == "export") {
        std::string tar_data = BrokerMigration::export_to_tar("/db");
        if (tar_data.empty()) {
            response.code = 500;
        } else {
            response.code = 200;
            response.content_type = "application/x-tar";
            response.filename = "broker_backup.tar";
            response.body = std::move(tar_data);
        }
    }
    else if (part[0] == "export2") {
        std::string tar_data = BrokerMigration::export_to_tar("/backup");
        if (tar_data.empty()) {
            response.code = 500;
        } else {
            response.code = 200;
            response.content_type = "application/x-tar";
            response.filename = "broker_backup2.tar";
            response.body = std::move(tar_data);
        }
    }
    else if (part[0] == "clear_log") {
        BrokerLog::clear();
        response.code = 303;
        response.location = "/";
    }
    // 4. Static files (.css, .js, .ico, .jpg)
    else if (ends_with(part[0], ".css") || ends_with(part[0], ".js") ||
             ends_with(part[0], ".ico") || ends_with(part[0], ".jpg")) {

        std::ifstream file("/web/" + part[0], std::ios::binary);
        if (file) {
            std::ostringstream ss;
            ss << file.rdbuf();
            response.code = 200;
            response.body = ss.str();

            if (ends_with(part[0], ".css")) response.content_type = "text/css";
            else if (ends_with(part[0], ".js")) response.content_type = "text/javascript";
            else if (ends_with(part[0], ".ico")) response.content_type = "image/x-icon";
            else if (ends_with(part[0], ".jpg")) response.content_type = "image/jpeg";
        } else {
            response.code = 404;
            response.body = "File not found";
        }
    }
    // 5. Device page
    else if (cnt == 1) {
        if (brokList.count(part[0])) {
            response.code = 200;
            response.body = BrokerView::pageDevice(brokList, part[0]);
        }
    }
    // 6. Charts (default period: minutes)
    else if (cnt == 2) {
        if (brokList.count(part[0]) && brokList[part[0]].count(part[1])) {
            time_t updated = brokList[part[0]][part[1]].updated;
            response.code = 200;
            response.body = BrokerView::pageChart(part[0], part[1], updated, "minutes");
        }
    }
    // 7. Sensor actions: Edit / Delete / period charts
    else if (cnt == 3) {
        if (part[2] == "edit") {
            if (!params.empty()) {
                // Parameters present — save the settings.
                // Serialize the map into a "var=val&var=val" string (Python-code style)
                std::string paramStr = "";
                for(auto const& [k, v] : params) { paramStr += k + "=" + v + "&"; }
                if (!paramStr.empty()) paramStr.pop_back();

                BrokerConf::insert2DB(part[0], part[1], paramStr);
                BrokerConf::removeFromList(part[0], part[1]);
                response.code = 303;
                response.location = "/" + part[0];
            } else {
                response.code = 200;
                response.body = BrokerView::pageEditSensor(part[0], part[1]);
            }
        }
        else if (part[2] == "delete") {
            if (brokList.count(part[0]) && brokList[part[0]].count(part[1])) {
                brokList[part[0]].erase(part[1]);
                if (brokList[part[0]].empty()) {
                    brokList.erase(part[0]);
                }
                BrokerConf::deleteFromDB(part[0], part[1]);
                response.code = 303;
                response.location = "/";
            }
        }
        else if (BrokerStat::is_valid_period(part[2])) { // minutes, hours, days...
            if (brokList.count(part[0]) && brokList[part[0]].count(part[1])) {
                time_t updated = brokList[part[0]][part[1]].updated;
                response.code = 200;
                response.body = BrokerView::pageChart(part[0], part[1], updated, part[2]);
            }
        }
    }

    return response;
}

#include "BrokerServer.h"
#include "BrokerConf.h" // SSID, PASSWORD, AP_SSID, AP_PASSWORD, SOCKET_PORT and other constants
#include "BrokerTimer.h"

#include <cstring>
#include <algorithm>
#include <sstream>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char* TAG = "BrokerServer";
static int sta_boot_retries = 0;
constexpr int MAX_STA_BOOT_RETRIES = 3;

// Parameters passed into the per-client FreeRTOS task
struct ClientTaskContext {
    BrokerServer* server;
    int client_sock;
    std::string client_ip;
};

BrokerServer::BrokerServer(BrokerController& ctrl)
    : controller(ctrl),
      subscribe_manager(ctrl, controller_mutex, is_running)
{
    controller.set_publish_callback([this](const std::string& dev, const std::string& sen, const std::string& val) {
        this->subscribe_manager.notify(dev, sen, val);
    });
    controller.set_subscribers_callback([this]() {
        return this->subscribe_manager.get_subscribers();
    });
    init_wifi_apsta();
}

BrokerServer::~BrokerServer() {
    stop();
}

// ======== WI-FI INITIALIZATION (AP + STA) ========

void BrokerServer::wifi_event_handler(void* arg, esp_event_base_t event_base,
                                      int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        sta_boot_retries = 0;
        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        BrokerTimer::set_wifi_connected(false);

        if (sta_boot_retries < MAX_STA_BOOT_RETRIES) {
            sta_boot_retries++;
            ESP_LOGW(TAG, "Router not found, retry %d/%d...", sta_boot_retries, MAX_STA_BOOT_RETRIES);
            esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "Router unavailable. Staying in AP mode until next scheduled retry.");
        }
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        sta_boot_retries = 0;
        BrokerServer* self = static_cast<BrokerServer*>(arg);
        self->controller.on_wifi_connected();
        ip_event_got_ip_t* event = (ip_event_got_ip_t*)event_data;
        ESP_LOGI(TAG, "STA got IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "Client connected to AP");
    }
}

void BrokerServer::init_wifi_apsta() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_t* ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_t* sta_netif = esp_netif_create_default_wifi_sta();
    (void)ap_netif;

    // Static STA IP when enabled in config (config.WIFI_ADDR analog)
#ifdef USE_STATIC_WIFI_IP
    esp_netif_dhcpc_stop(sta_netif);
    esp_netif_ip_info_t ip_info = {};
    ip_info.ip.addr = esp_ip4addr_aton(WIFI_STATIC_IP);
    ip_info.gw.addr = esp_ip4addr_aton(WIFI_STATIC_GW);
    ip_info.netmask.addr = esp_ip4addr_aton(WIFI_STATIC_MASK);
    esp_netif_set_ip_info(sta_netif, &ip_info);

    // Set the primary DNS (router gateway) and a fallback (8.8.8.8)
    esp_netif_dns_info_t dns_main = {};
    dns_main.ip.u_addr.ip4.addr = esp_ip4addr_aton(WIFI_STATIC_GW);
    dns_main.ip.type = ESP_IPADDR_TYPE_V4;
    ESP_ERROR_CHECK(esp_netif_set_dns_info(sta_netif, ESP_NETIF_DNS_MAIN, &dns_main));

    esp_netif_dns_info_t dns_backup = {};
    dns_backup.ip.u_addr.ip4.addr = esp_ip4addr_aton("8.8.8.8");
    dns_backup.ip.type = ESP_IPADDR_TYPE_V4;
    ESP_ERROR_CHECK(esp_netif_set_dns_info(sta_netif, ESP_NETIF_DNS_BACKUP, &dns_backup));
#else
    (void)sta_netif;
#endif

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &BrokerServer::wifi_event_handler, this, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &BrokerServer::wifi_event_handler, this, nullptr));

    // Access point (AP) configuration
    wifi_config_t ap_config = {};
    strncpy((char*)ap_config.ap.ssid, AP_SSID, sizeof(ap_config.ap.ssid));
    ap_config.ap.ssid_len = strlen(AP_SSID);
    strncpy((char*)ap_config.ap.password, AP_PASSWORD, sizeof(ap_config.ap.password));
    ap_config.ap.channel = AP_CHANNEL;
    ap_config.ap.max_connection = std::min(AP_MAX_CLIENTS, 10);
    ap_config.ap.authmode = (strlen(AP_PASSWORD) == 0) ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_WPA2_PSK;
    ap_config.ap.pmf_cfg.capable = false;  // Disable 802.11w PMF / SA Query for compatibility with ESP clients
    ap_config.ap.pmf_cfg.required = false;

    // Station (STA) configuration
    wifi_config_t sta_config = {};
    sta_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    strncpy((char*)sta_config.sta.ssid, SSID, sizeof(sta_config.sta.ssid));
    strncpy((char*)sta_config.sta.password, PASSWORD, sizeof(sta_config.sta.password));



    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_LOGI(TAG, "Wi-Fi APSTA started. AP SSID: %s", AP_SSID);
}

// ======== SERVER START AND STOP ========

void BrokerServer::start() {
    if (is_running) return;

    // Create the listening TCP socket
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (listen_sock < 0) {
        ESP_LOGE(TAG, "Unable to create socket: errno %d", errno);
        return;
    }

    int opt = 1;
    setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in dest_addr = {};
    dest_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(SOCKET_PORT);

    if (bind(listen_sock, (struct sockaddr*)&dest_addr, sizeof(dest_addr)) != 0) {
        ESP_LOGE(TAG, "Socket unable to bind: errno %d", errno);
        close(listen_sock);
        listen_sock = -1;
        return;
    }

    if (listen(listen_sock, SOCKET_MAX_CLIENTS) != 0) {
        ESP_LOGE(TAG, "Error occurred during listen: errno %d", errno);
        close(listen_sock);
        listen_sock = -1;
        return;
    }

    is_running = true;
    ESP_LOGI(TAG, "Broker-Server listening on port %d...", SOCKET_PORT);

    // Launch the background connection-accept task
    xTaskCreate(&BrokerServer::accept_task, "broker_accept", 4096, this, 5, nullptr);
}

void BrokerServer::stop() {
    is_running = false;
    if (listen_sock >= 0) {
        close(listen_sock);
        listen_sock = -1;
    }
}

void BrokerServer::tick() {
    std::lock_guard<std::mutex> lock(controller_mutex);
    controller.after_action();
}

// Accept loop: one FreeRTOS task per client, bounded by SOCKET_MAX_CLIENTS
void BrokerServer::accept_task(void* arg) {
    BrokerServer* self = static_cast<BrokerServer*>(arg);

    while (self->is_running) {
        struct sockaddr_in source_addr;
        socklen_t addr_len = sizeof(source_addr);
        int client_sock = accept(self->listen_sock, (struct sockaddr*)&source_addr, &addr_len);

        if (client_sock < 0) {
            if (self->is_running) {
                ESP_LOGW(TAG, "Accept error: errno %d", errno);
                vTaskDelay(pdMS_TO_TICKS(50));
            }
            continue;
        }

        if (self->conn_cnt >= SOCKET_MAX_CLIENTS) {
            ESP_LOGW(TAG, "Max clients reached, rejecting connection");
            close(client_sock);
            continue;
        }

        char ip_str[16];
        inet_ntoa_r(source_addr.sin_addr, ip_str, sizeof(ip_str));

        auto* ctx = new ClientTaskContext{self, client_sock, std::string(ip_str)};
        // 8 KB stack per client task (std::string and file operations need headroom)
        if (xTaskCreate(&BrokerServer::client_task, "broker_client", 8192, ctx, 5, nullptr) != pdPASS) {
            ESP_LOGE(TAG, "Failed to create client task");
            close(client_sock);
            delete ctx;
        }
    }

    vTaskDelete(nullptr);
}

void BrokerServer::client_task(void* arg) {
    ClientTaskContext* ctx = static_cast<ClientTaskContext*>(arg);
    ctx->server->handle_client(ctx->client_sock, ctx->client_ip);
    delete ctx;
    vTaskDelete(nullptr);
}

// ======== CLIENT HANDLING ========

void BrokerServer::send_all(int sock, const std::string& data) {
    size_t total_sent = 0;
    const char* ptr = data.data();
    size_t len = data.size();

    while (total_sent < len) {
        ssize_t sent = send(sock, ptr + total_sent, len - total_sent, 0);
        if (sent <= 0) {
            break;
        }
        total_sent += sent;
    }
}

// Serve a single connection: read one request, dispatch it, reply and close.
// Subscribe connections are handed over to BrokerSubscribe and stay open.
void BrokerServer::handle_client(int client_sock, const std::string& client_ip) {
    conn_cnt++;

    // 5-second read/write timeout (conn.settimeout(5.0) analog in Python)
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    int nodelay = 1;
    setsockopt(client_sock, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    // Read the first chunk of the request
    std::string raw_request;
    char rx_buf[1024];
    ssize_t len = recv(client_sock, rx_buf, sizeof(rx_buf) - 1, 0);

    if (len > 0) {
        raw_request.append(rx_buf, len);

        // For POST requests whose body arrives in a separate TCP packet, read the rest
        size_t header_end = raw_request.find("\r\n\r\n");
        if (header_end != std::string::npos) {
            size_t cl_pos = raw_request.find("Content-Length:");
            if (cl_pos == std::string::npos) {
                cl_pos = raw_request.find("content-length:");
            }
            if (cl_pos != std::string::npos && cl_pos < header_end) {
                size_t val_start = cl_pos + 15;
                size_t val_end = raw_request.find("\r\n", val_start);
                int content_length = std::stoi(raw_request.substr(val_start, val_end - val_start));
                size_t body_received = raw_request.size() - (header_end + 4);

                while ((int)body_received < content_length) {
                    ssize_t r = recv(client_sock, rx_buf, sizeof(rx_buf) - 1, 0);
                    if (r <= 0) break;
                    raw_request.append(rx_buf, r);
                    body_received += r;
                }
            }
        }

        ParsedRequest req = parse_request(raw_request);
        req.client_ip = client_ip;

        // Plain TCP protocol: subscribe commands or pub/ret requests
        if (req.type == RequestType::PLAIN) {
            if (BrokerSubscribe::is_subscribe_cmd(req.path)) {
                subscribe_manager.handle_client(client_sock, client_ip, req.path);
            } else {
                std::string plain_resp;
                {
                    std::lock_guard<std::mutex> lock(controller_mutex);
                    plain_resp = controller.parse_broker_request(req.path);
                }
                send_all(client_sock, plain_resp);
            }
        }
        else if (req.type == RequestType::HTTP) {
            HttpResponse resp;
            {
                std::lock_guard<std::mutex> lock(controller_mutex);
                resp = controller.parse_http_request(req.path, req.params);
            }

            // Build the response head according to the status code
            std::string headers;
            if (resp.code == 404) {
                headers = "HTTP/1.1 404 Not Found\r\n"
                          "Content-Type: text/plain; charset=utf-8\r\n"
                          "Connection: close\r\n\r\n"
                          "Error: Invalid URL";
                send_all(client_sock, headers);
            }
            else if (resp.code == 303) {
                std::string loc = resp.location.empty() ? "/" : resp.location;
                headers = "HTTP/1.1 303 See Other\r\n"
                          "Location: " + loc + "\r\n"
                          "Connection: close\r\n\r\n";
                send_all(client_sock, headers);
            }
            else if (resp.code == 500) {
                headers = "HTTP/1.1 500 Internal Server Error\r\n"
                          "Content-Type: text/plain; charset=utf-8\r\n"
                          "Connection: close\r\n\r\n"
                          "Error: Internal Server Error";
                send_all(client_sock, headers);
            }
            else {
                headers = "HTTP/1.1 200 OK\r\n";

                // Support pre-compressed JS files (.gz.js)
                if (req.path.size() >= 6 &&
                    req.path.compare(req.path.size() - 6, 6, ".gz.js") == 0) {
                    headers += "Content-Encoding: gzip\r\n";
                }

                if (resp.content_type == "text/html" || !resp.filename.empty()) {
                    headers += "Cache-Control: no-cache\r\n";
                } else {
                    headers += "Cache-Control: max-age=31536000, immutable\r\n";
                }

                if (!resp.filename.empty()) {
                    headers += "Content-Type: " + resp.content_type + "\r\n";
                    headers += "Content-Disposition: attachment; filename=\"" + resp.filename + "\"\r\n";
                } else if (resp.content_type == "image/x-icon") {
                    headers += "Content-Type: " + resp.content_type + "\r\n";
                } else {
                    headers += "Content-Type: " + resp.content_type + "; charset=utf-8\r\n";
                }

                headers += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
                headers += "X-Content-Type-Options: nosniff\r\n";
                headers += "Connection: close\r\n\r\n";

                send_all(client_sock, headers);
                if (!resp.body.empty()) {
                    send_all(client_sock, resp.body);
                }
            }
        }
    }

    close(client_sock);
    conn_cnt--;

    {
        std::lock_guard<std::mutex> lock(controller_mutex);
        controller.after_action();
    }
}

// ======== REQUEST PARSING AND URL DECODING ========

ParsedRequest BrokerServer::parse_request(const std::string& raw_request) {
    ParsedRequest data;

    // Strip trailing \r\n from raw commands
    std::string trimmed = raw_request;
    while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n')) {
        trimmed.pop_back();
    }
    if (trimmed.empty()) return data;

    size_t first_line_end = raw_request.find('\n');
    std::string first_line = (first_line_end != std::string::npos)
                                 ? raw_request.substr(0, first_line_end)
                                 : trimmed;
    while (!first_line.empty() && (first_line.back() == '\r' || first_line.back() == '\n')) {
        first_line.pop_back();
    }

    // Split the first line by spaces
    std::vector<std::string> tokens;
    std::istringstream iss(first_line);
    std::string tok;
    while (iss >> tok) {
        tokens.push_back(tok);
    }

    if (tokens.size() == 1) {
        // PLAIN request from a sensor or panel (e.g. pub/meteo/temp/28.7)
        std::string path = tokens[0];
        if (!path.empty() && path.back() == '/') {
            path.pop_back();
        }
        data.type = RequestType::PLAIN;
        data.path = path;
    }
    else if (tokens.size() == 3) {
        // HTTP request: METHOD /path?query HTTP/1.1
        data.type = RequestType::HTTP;
        data.method = tokens[0];

        std::string raw_uri = tokens[1];
        std::string param_str;

        size_t q_pos = raw_uri.find('?');
        if (q_pos != std::string::npos) {
            data.path = raw_uri.substr(0, q_pos);
            param_str = raw_uri.substr(q_pos + 1);
        } else {
            data.path = raw_uri;
        }

        if (data.path.size() > 1 && data.path.back() == '/') {
            data.path.pop_back();
        }

        // Extract the POST body (after the empty \r\n\r\n line)
        size_t body_pos = raw_request.find("\r\n\r\n");
        if (body_pos != std::string::npos) {
            std::string body = raw_request.substr(body_pos + 4);
            if (!body.empty()) {
                if (!param_str.empty()) param_str += "&";
                param_str += body;
            }
        }

        data.params = parse_query_params(param_str);
    }

    return data;
}

std::unordered_map<std::string, std::string> BrokerServer::parse_query_params(const std::string& param_str) {
    std::unordered_map<std::string, std::string> result;
    if (param_str.empty()) return result;

    std::istringstream ss(param_str);
    std::string pair;
    while (std::getline(ss, pair, '&')) {
        size_t eq_pos = pair.find('=');
        if (eq_pos != std::string::npos) {
            std::string key = url_decode(pair.substr(0, eq_pos));
            std::string val = url_decode(pair.substr(eq_pos + 1));
            result[key] = val;
        }
    }
    return result;
}

std::string BrokerServer::url_decode(const std::string& str) {
    std::string result;
    result.reserve(str.size());

    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '+') {
            result += ' ';
        } else if (str[i] == '%' && i + 2 < str.size()) {
            std::string hex = str.substr(i + 1, 2);
            char* endptr = nullptr;
            long val = std::strtol(hex.c_str(), &endptr, 16);
            if (endptr == hex.c_str() + 2) {
                result += static_cast<char>(val);
                i += 2;
            } else {
                result += '%';
            }
        } else {
            result += str[i];
        }
    }
    return result;
}

#pragma once

#include <string>
#include <unordered_map>
#include <atomic>
#include <mutex>
#include "esp_err.h"
#include "esp_event.h"

#include "BrokerController.h"
#include "BrokerSubscribe.h"

enum class RequestType {
    UNKNOWN,
    PLAIN,
    HTTP
};

struct ParsedRequest {
    RequestType type = RequestType::UNKNOWN;
    std::string method;
    std::string path;
    std::unordered_map<std::string, std::string> params;
    std::string client_ip;
};

class BrokerServer {
private:
    BrokerController& controller;
    std::mutex controller_mutex; // Защита brokList при одновременных запросах

    int listen_sock = -1;
    std::atomic<bool> is_running{false};
    std::atomic<int> conn_cnt{0};

    BrokerSubscribe subscribe_manager;

    // Инициализация Wi-Fi (AP + STA)
    void init_wifi_apsta();
    static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                   int32_t event_id, void* event_data);

    // Сетевой цикл и обработка клиентов (аналог main.py и onNewClient)
    static void accept_task(void* arg);
    static void client_task(void* arg);
    void handle_client(int client_sock, const std::string& client_ip);

    // Парсинг запросов и декодирование URL
    ParsedRequest parse_request(const std::string& raw_request);
    std::unordered_map<std::string, std::string> parse_query_params(const std::string& param_str);
    std::string url_decode(const std::string& str);
    void send_all(int sock, const std::string& data);

public:
    explicit BrokerServer(BrokerController& ctrl);
    ~BrokerServer();

    void start();
    void stop();
    void tick(); // Периодический вызов check_timer()
};
#pragma once

#include <string>
#include <unordered_map>
#include <vector>
#include <time.h>
#include <functional>

// Предварительное объявление зависимостей (будем реализовывать их следующими)
class BrokerTimer;
class BrokerStat;
struct Subscriber;
// Структура для хранения значения и времени обновления
struct SensorData {
    std::string value;
    time_t updated;
};

// Аналог питоновского словаря: self.brokList = {}
// [Устройство] -> [Датчик] -> [Данные]
using SensorMap = std::unordered_map<std::string, SensorData>;
using DeviceMap = std::unordered_map<std::string, SensorMap>;

// Структура для возврата ответа HTTP сервера
struct HttpResponse {
    int code;
    std::string body;
    std::string content_type = "text/html"; 
    std::string location = ""; // Для редиректов (HTTP 303)
    std::string filename;
};

using PublishCallback = std::function<void(const std::string& device,
                                           const std::string& sensor,
                                           const std::string& value)>;
                                           

class BrokerController {
private:
    DeviceMap brokList;
    BrokerTimer& brotime;
    BrokerStat& broker_stat;
    PublishCallback on_publish;
    std::function<std::vector<Subscriber>()> on_get_subscribers;

    // Вспомогательные функции, которых нет в стандартном C++
    std::vector<std::string> split(const std::string& str, char delimiter);
    bool ends_with(const std::string& str, const std::string& suffix);

    void check_dirs();
    void conf_to_brok_list_migrate();
    void update_time();

    bool copy_file(const std::string& src_path, const std::string& dst_path);
    void sync_and_restore_backups();

public:
    // Конструктор получает ссылки на таймер и статистику
    BrokerController(BrokerTimer& timer, BrokerStat& stat);

    time_t to_local_timestamp(time_t utc_ts) const;

    void set_publish_callback(PublishCallback cb) { on_publish = std::move(cb); }
    
    void after_action();

    void on_wifi_connected();

    // Маршрутизатор для MQTT-подобных запросов (возвращает JSON-строку или статус)
    std::string parse_broker_request(const std::string& path);

    // Маршрутизатор для HTTP запросов
    HttpResponse parse_http_request(const std::string& path, 
                                    const std::unordered_map<std::string, std::string>& params);

    void insert_to_brok_list(const std::string& device,
                             const std::string& sensor,
                             const std::string& value = "",
                             time_t updated = 0 );
    
    const DeviceMap& get_brok_list() const { return brokList; }

    void set_subscribers_callback(std::function<std::vector<Subscriber>()> cb) {
        on_get_subscribers = std::move(cb);
    }
};
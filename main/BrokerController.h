#pragma once

#include <string>
#include <unordered_map>
#include <vector>
#include <time.h>

// Предварительное объявление зависимостей (будем реализовывать их следующими)
class BrokerTimer;
class BrokerStat;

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

class BrokerController {
private:
    DeviceMap brokList;
    BrokerTimer& brotime;
    BrokerStat& broker_stat;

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

    void after_action();

    // Маршрутизатор для MQTT-подобных запросов (возвращает JSON-строку или статус)
    std::string parse_broker_request(const std::string& path);

    // Маршрутизатор для HTTP запросов
    HttpResponse parse_http_request(const std::string& path, const std::unordered_map<std::string, std::string>& params);

    void insert_to_brok_list(const std::string& device, const std::string& sensor, const std::string& value = "");
    
    const DeviceMap& get_brok_list() const { return brokList; }
};
#pragma once

#include <string>
#include <vector>
#include <time.h>
#include "BrokerSubscribe.h"

struct SubscriberInfo {
    std::string ip;
    std::string device;
    std::string sensor;
    time_t connected_at = 0;
};

class BrokerView {
private:
    static std::string format_time(time_t updated);
    static std::string to_upper(const std::string& str);
    static std::string join_strings(const std::vector<std::string>& items, const std::string& delimiter);
    static bool is_numeric(const std::string& str, double& out_val);

public:
// Главная страница со сводной таблицей устройств, датчиков и подписчиков
    static std::string pageMain(const DeviceMap& brokList,
                                const std::vector<Subscriber>& subscribers = {});

    // Страница конкретного устройства с виджетами (шкалы, переключатели, текст, фото)
    static std::string pageDevice(const DeviceMap& brokList, const std::string& device);

    // Страница графика статистики (MicroGraph)
    static std::string pageChart(const std::string& device, const std::string& sensor,
                                 time_t updated, const std::string& currPeriod = "minutes");

    // Форма редактирования настроек датчика
    static std::string pageEditSensor(const std::string& device, const std::string& sensor);

    // Форма добавления нового датчика
    static std::string pageAddSensor(const std::string& device = "");
};
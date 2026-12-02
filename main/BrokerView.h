#pragma once

#include <string>
#include <vector>
#include <time.h>
#include "BrokerSubscribe.h"

// Plain-data view of a subscriber for the main page table
struct SubscriberInfo {
    std::string ip;
    std::string device;
    std::string sensor;
    time_t connected_at = 0;
};

// HTML page generator for the web UI. All methods are static and return
// complete HTML documents as strings; styling/scripts come from /web.
class BrokerView {
private:
    static std::string format_time(time_t updated);
    static std::string to_upper(const std::string& str);
    static std::string join_strings(const std::vector<std::string>& items, const std::string& delimiter);
    static bool is_numeric(const std::string& str, double& out_val);

public:
    // Main page: summary table of devices, sensors and active subscribers
    static std::string pageMain(const DeviceMap& brokList,
                                const std::vector<Subscriber>& subscribers = {});

    // Device page with widgets (gauges, switches, text, photos)
    static std::string pageDevice(const DeviceMap& brokList, const std::string& device);

    // Statistics chart page (MicroGraph)
    static std::string pageChart(const std::string& device, const std::string& sensor,
                                 time_t updated, const std::string& currPeriod = "minutes");

    // Sensor settings edit form
    static std::string pageEditSensor(const std::string& device, const std::string& sensor);

    // New sensor form
    static std::string pageAddSensor(const std::string& device = "");
};

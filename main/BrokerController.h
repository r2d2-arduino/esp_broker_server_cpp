#pragma once

#include <string>
#include <unordered_map>
#include <vector>
#include <time.h>
#include <functional>

// Forward declarations of dependencies
class BrokerTimer;
class BrokerStat;
struct Subscriber;

// Last known value of a sensor and its update timestamp
struct SensorData {
    std::string value;
    time_t updated;
};

// Python dict analog: self.brokList = {}
// [Device] -> [Sensor] -> [Data]
using SensorMap = std::unordered_map<std::string, SensorData>;
using DeviceMap = std::unordered_map<std::string, SensorMap>;

// HTTP response description returned to BrokerServer
struct HttpResponse {
    int code;
    std::string body;
    std::string content_type = "text/html";
    std::string location = ""; // For redirects (HTTP 303)
    std::string filename;
};

// Called after every successful publish so subscribers can be notified
using PublishCallback = std::function<void(const std::string& device,
                                           const std::string& sensor,
                                           const std::string& value)>;


// Central broker logic: owns the device/sensor value store, routes plain TCP
// and HTTP requests, and coordinates timekeeping, statistics and persistence.
class BrokerController {
private:
    DeviceMap brokList;
    BrokerTimer& brotime;
    BrokerStat& broker_stat;
    PublishCallback on_publish;
    std::function<std::vector<Subscriber>()> on_get_subscribers;

    // String helpers missing from standard C++
    std::vector<std::string> split(const std::string& str, char delimiter);
    bool ends_with(const std::string& str, const std::string& suffix);

    void check_dirs();
    void conf_to_brok_list_migrate();
    void update_time();

    bool copy_file(const std::string& src_path, const std::string& dst_path);
    void sync_and_restore_backups();

public:
    // Constructor takes references to the timer and statistics engines
    BrokerController(BrokerTimer& timer, BrokerStat& stat);

    // Convert a UTC timestamp to local time using TIMEZONE / DST_OFFSET
    time_t to_local_timestamp(time_t utc_ts) const;

    void set_publish_callback(PublishCallback cb) { on_publish = std::move(cb); }

    // Periodic housekeeping: scheduler ticks and broker date/sunrise refresh
    void after_action();

    // Hook called once the STA interface gets an IP address
    void on_wifi_connected();

    // Router for MQTT-like plain requests (returns a JSON string or a status)
    std::string parse_broker_request(const std::string& path);

    // Router for HTTP requests (web UI, static files, forms, exports)
    HttpResponse parse_http_request(const std::string& path,
                                    const std::unordered_map<std::string, std::string>& params);

    // Store a value; updated == 0 means "timestamp it with the current time"
    void insert_to_brok_list(const std::string& device,
                             const std::string& sensor,
                             const std::string& value = "",
                             time_t updated = 0 );

    const DeviceMap& get_brok_list() const { return brokList; }

    void set_subscribers_callback(std::function<std::vector<Subscriber>()> cb) {
        on_get_subscribers = std::move(cb);
    }
};

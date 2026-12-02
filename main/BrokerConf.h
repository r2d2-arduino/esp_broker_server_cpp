#pragma once

#include <string>
#include <unordered_map>

// ======== SYSTEM CONSTANTS (config.py analog) ========
#if __has_include("Config.h")
    #include "Config.h"
#endif

#ifndef SSID
    #define SSID "WIFI_NAME"
#endif

#ifndef PASSWORD
    #define PASSWORD "WIFI_PASSWORD"
#endif

#ifndef AP_SSID
    #define AP_SSID "ESP-NET"
#endif

#ifndef AP_PASSWORD
    #define AP_PASSWORD "12345678"
#endif

// Uncomment for a static client IP (WIFI_ADDR analog in config.py)
#define USE_STATIC_WIFI_IP
constexpr const char* WIFI_STATIC_IP     = "192.168.0.120";
constexpr const char* WIFI_STATIC_MASK   = "255.255.255.0";
constexpr const char* WIFI_STATIC_GW     = "192.168.0.1";


constexpr int         AP_MAX_CLIENTS     = 10;
constexpr int         AP_CHANNEL         = 10;

constexpr int         SOCKET_PORT        = 80;
constexpr int         SOCKET_MAX_CLIENTS = 16;

constexpr const char* TIME_HOST          = "2.europe.pool.ntp.org";
constexpr int         TIMEZONE           = 2;
constexpr int         DST_OFFSET         = 1;

constexpr const char* SUNRISE_LAT        = "50.4500336";
constexpr const char* SUNRISE_LNG        = "30.5241361";

// ======== SENSOR SETTINGS (DEFAULT_PARAMS analog) ========

// Per-sensor presentation settings stored in /db/<device>.<sensor>.conf
struct SensorParams {
    std::string name     = "";
    std::string unit     = "";
    int         min      = 0;
    int         max      = 100;
    int         revert   = 0;
    int         accuracy = 1;
    std::string type     = "default"; // default / switch / photo / text
    std::string link     = "";
};

// Sensor configuration store: RAM cache backed by files in /db with a /backup mirror.
// Config files use a "key=value&key=value" serialization format.
class BrokerConf {
private:
    // In-memory configuration cache: [device][sensor] -> SensorParams
    static std::unordered_map<std::string, std::unordered_map<std::string, SensorParams>> paramList;

    // Parse an integer, falling back to default_val on empty or invalid input
    static int parse_int_safe(const std::string& str, int default_val);
    // Apply a single key=value pair to a SensorParams structure
    static void apply_key_value(SensorParams& params, const std::string& key, const std::string& val);

public:
    // Get sensor settings with defaults filled in (name falls back to the sensor id)
    static SensorParams getParams(const std::string& device, const std::string& sensor);

    // Filesystem operations (/db/<device>.<sensor>.conf, mirrored into /backup)
    static void insert2DB(const std::string& device, const std::string& sensor, const std::string& params_str);
    static void deleteFromDB(const std::string& device, const std::string& sensor);
    static SensorParams getFromDB(const std::string& device, const std::string& sensor);

    // RAM cache operations (cache miss loads the config from disk)
    static void add2List(const std::string& device, const std::string& sensor, const SensorParams& params);
    static void removeFromList(const std::string& device, const std::string& sensor);
    static SensorParams getFromList(const std::string& device, const std::string& sensor);
};

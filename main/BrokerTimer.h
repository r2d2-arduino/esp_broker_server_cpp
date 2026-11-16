#pragma once

#include <string>
#include <atomic>
#include <time.h>
#include <sys/time.h>

class BrokerTimer {
private:
    int prev_day = 0;
    int prev_hour = 25;
    int prev_minute = 60;

    static std::atomic<bool> wifi_actualed;
    std::atomic<bool> time_actualed{false};
    std::atomic<bool> sunrise_actualed{false};
    std::atomic<bool> is_syncing{false};

    std::string sunrise = "";
    std::string sunset = "";
    std::atomic<time_t> sunrise_updated{0};

    void apply_timezone();
    std::string http_get_request(const std::string& url);

public:
    BrokerTimer();

    static void set_wifi_connected(bool connected) { wifi_actualed = connected; }
    static bool is_wifi_connected() { return wifi_actualed.load(); }

    time_t save_time();
    time_t load_time();
    bool sync_time(); // Фоновая задача: SNTP + восход/закат

    void save_sunrise();
    void load_sunrise();
    bool sync_sunrise();

    std::string get_sunrise() const { return sunrise; }
    std::string get_sunset() const { return sunset; }
    time_t get_sunrise_updated() const { return sunrise_updated.load(); }

    void on_wifi_connected();
    void launch_wifi();

    time_t get_time_tz() const;
    struct tm get_curr_time() const;
    struct tm get_time_from_int(time_t value) const;

    void check_timer();

    bool every_day();
    bool every_hour();
    bool every_10_minute();
    bool every_minute();
};
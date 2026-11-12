#pragma once

#include <string>
#include <time.h>
#include <sys/time.h>

class BrokerTimer {
private:
    int prev_day = 0;
    int prev_hour = 25;
    int prev_minute = 60;

    bool wifi_actualed = false;
    bool time_actualed = false;
    bool sunrise_actualed = false;

    std::string sunrise = "";
    std::string sunset = "";
    
    // Вспомогательная функция для HTTP GET (для API восхода/заката)
    std::string http_get_request(const std::string& url);

public:
    BrokerTimer();

    // ======== ВРЕМЯ И СИНХРОНИЗАЦИЯ ========
    
    time_t save_time();
    time_t load_time();
    bool sync_time(); // SNT/NTP синхронизация

    // ======== ВОСХОД И ЗАКАТ ========
    
    void save_sunrise();
    void load_sunrise();
    bool sync_sunrise();

    // ======== УТИЛИТЫ WIFI И ВРЕМЕНИ ========
    
    void launch_wifi(); 
    void launch_wifi_2();

    time_t get_time_tz() const; // Время с учетом часового пояса
    struct tm get_curr_time() const; // Распакованная структура tm
    struct tm get_time_from_int(time_t value) const;

    // ======== ПЛАНИРОВЩИК (SCHEDULER) ========
    
    void check_timer(); // Вызывается регулярно (на замену afterAction)
    
    bool every_day();
    bool every_hour();
    bool every_10_minute();
    bool every_minute();
};
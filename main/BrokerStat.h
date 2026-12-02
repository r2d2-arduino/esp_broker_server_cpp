#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <time.h>

// Values and axis labels ready to be embedded into a MicroGraph chart
struct ChartData {
    std::vector<std::string> data;
    std::vector<std::string> labels;
};

// Time-series statistics engine. Each sensor has a /db/<device>.<sensor>.stat file
// with six semicolon-separated rows: updated marker, minutes, hours, days, weeks, months.
// Incoming values are stored per minute and averaged into the coarser periods;
// a /backup copy is refreshed once a day.
class BrokerStat {
private:
    std::unordered_map<std::string, int> periods;

    // Helper methods
    std::vector<std::string> split(const std::string& str, char delimiter);
    std::string join(const std::vector<std::string>& vec, const std::string& delimiter);

    // File operations
    void make_backup(const std::string& path, const std::string& data);
    std::vector<std::string> get_default_data(const std::string& period);

    // Calendar math
    int get_curr_week(int wday, int tday);
    std::string avg_value(const std::string& old_value, const std::string& new_value);
    int prev_hour(int hour);
    int days_in_month(int month, int year);
    int prev_day(int day, int month, int year);
    int has_hi_day(int year);
    int prev_month(int month);
    int prev_week(int week);
    std::vector<int> prev_week_days(int wday, int day, int month, int year);

    // Period rotation for charts (Shifting Area)
    std::vector<int> get_shifted_period(const std::string& period, const struct tm& curr_time);
    std::vector<int> shifted_minutes(int minute);
    std::vector<int> shifted_hours(int hour);
    std::vector<int> shifted_days(int day, int month, int year);
    std::vector<int> shifted_weeks(int week);
    std::vector<int> shifted_months(int month);

    // Classify a value as "int", "float" or "str"
    std::string check_value(const std::string& v);

    bool load_stat_file(const std::string& file_path,
                        std::vector<std::string>& updated,
                        std::vector<std::string>& minutes,
                        std::vector<std::string>& hours,
                        std::vector<std::string>& days,
                        std::vector<std::string>& weeks,
                        std::vector<std::string>& months);

public:
    BrokerStat();

    // Build chart data and labels for BrokerView, rotated so the newest point is last
    ChartData get_chart_data_n_labels(const std::string& device, const std::string& sensor, const std::string& currPeriod, time_t updated_time);

    // Load one row of the statistics file for the given period
    std::vector<std::string> find(const std::string& device, const std::string& sensor, const std::string& period);

    // Main store-and-aggregate entry point (called from BrokerController)
    bool insert(const std::string& device, const std::string& sensor, const std::string& value, const struct tm& curr_time);

    static bool is_valid_period(const std::string& period);
};

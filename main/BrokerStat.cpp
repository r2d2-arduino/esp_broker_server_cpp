#include "BrokerStat.h"
#include "esp_log.h"
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cmath>
#include <sys/stat.h>

static const char *TAG = "BrokerStat";

BrokerStat::BrokerStat() {
    periods = {
        {"updated", 0},
        {"minutes", 1},
        {"hours",   2},
        {"days",    3},
        {"weeks",   4},
        {"months",  5}
    };
}

bool BrokerStat::is_valid_period(const std::string& period) {
    return period == "minutes" || period == "hours" || period == "days" ||
           period == "weeks" || period == "months";
}

// --- Helper functions ---

std::vector<std::string> BrokerStat::split(const std::string& str, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream tokenStream(str);
    while (std::getline(tokenStream, token, delimiter)) {
        tokens.push_back(token);
    }
    return tokens;
}

std::string BrokerStat::join(const std::vector<std::string>& vec, const std::string& delimiter) {
    std::ostringstream os;
    for (size_t i = 0; i < vec.size(); ++i) {
        os << vec[i];
        if (i != vec.size() - 1) os << delimiter;
    }
    return os.str();
}

std::string BrokerStat::check_value(const std::string& v) {
    try {
        size_t pos;
        float val = std::stof(v, &pos);
        if (pos == v.length()) { // The whole string must be a number
            if (val == std::floor(val)) return "int";
            return "float";
        }
    } catch (...) {}
    return "str";
}

// --- Calendar math ---

int BrokerStat::get_curr_week(int wday, int tday) {
    // In C++ tm_wday = 0 (Sunday); adapt here if weeks must start on Monday.
    // tday is the day of year (0..365)
    int wdif = (tday - wday - 1 + 7) % 7;
    int week = (tday - wday - 1 - wdif) / 7;
    if (wdif > 3) week += 1;
    return week;
}

std::string BrokerStat::avg_value(const std::string& old_value, const std::string& new_value) {
    if (old_value == "-") return new_value;
    try {
        float old_v = std::stof(old_value);
        float new_v = std::stof(new_value);

        char buf[32];
        snprintf(buf, sizeof(buf), "%.2f", (old_v + new_v) / 2.0f);
        return std::string(buf);
    } catch (...) {
        return new_value;
    }
}

int BrokerStat::prev_hour(int hour) { return (hour > 0) ? hour - 1 : 23; }
int BrokerStat::prev_month(int month) { return (month > 1) ? month - 1 : 12; }
int BrokerStat::prev_week(int week) { return (week > 1) ? week - 1 : 52; }
int BrokerStat::has_hi_day(int year) { return (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 1 : 0; }

int BrokerStat::days_in_month(int month, int year) {
    // month 1..12
    int dayCount[] = {0, 31, 28 + has_hi_day(year), 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month >= 1 && month <= 12) return dayCount[month];
    return 30;
}

int BrokerStat::prev_day(int day, int month, int year) {
    if (day > 1) return day - 1;
    return days_in_month(prev_month(month), year);
}

std::vector<int> BrokerStat::prev_week_days(int wday, int day, int month, int year) {
    int pointDay = day;
    std::vector<int> weekDays(7, 0);

    while (wday > 0) {
        wday--;
        pointDay = prev_day(pointDay, month, year);
    }

    for (int i = 6; i >= 0; i--) {
        pointDay = prev_day(pointDay, month, year);
        weekDays[i] = pointDay;
    }
    return weekDays;
}

std::vector<std::string> BrokerStat::get_default_data(const std::string& period) {
    if (period == "minutes") return std::vector<std::string>(60, "-");
    if (period == "hours") return std::vector<std::string>(24, "-");
    if (period == "days") return std::vector<std::string>(32, "-"); // 0..31
    if (period == "weeks") return std::vector<std::string>(54, "-"); // 0..53
    if (period == "months") return std::vector<std::string>(13, "-"); // 0..12
    return {};
}

void BrokerStat::make_backup(const std::string& path, const std::string& data) {
    std::ofstream file(path);
    if (file.is_open()) {
        file << data;
    } else {
        ESP_LOGE(TAG, "Backup error: %s", path.c_str());
    }
}

// --- Core logic ---

bool BrokerStat::load_stat_file(const std::string& file_path,
                                std::vector<std::string>& updated,
                                std::vector<std::string>& minutes,
                                std::vector<std::string>& hours,
                                std::vector<std::string>& days,
                                std::vector<std::string>& weeks,
                                std::vector<std::string>& months) {
    std::ifstream file(file_path);
    if (!file.is_open()) return false;

    std::string line;
    std::vector<std::string> rows;
    while (std::getline(file, line)) {
        rows.push_back(line);
    }
    file.close();

    if (rows.size() < 6) return false;

    updated = split(rows[0], ';');
    minutes = split(rows[1], ';');
    hours   = split(rows[2], ';');
    days    = split(rows[3], ';');
    weeks   = split(rows[4], ';');
    months  = split(rows[5], ';');

    return updated.size() >= 6 && !minutes.empty() && !hours.empty() &&
           !days.empty() && !weeks.empty() && !months.empty();
}

// Read one period row from /db, falling back to /backup, then to empty defaults
std::vector<std::string> BrokerStat::find(const std::string& device, const std::string& sensor, const std::string& period) {
    if (!periods.count(period)) return {};

    std::string paths[2] = {
        "/db/" + device + "." + sensor + ".stat",
        "/backup/" + device + "." + sensor + ".stat"
    };

    int target_line = periods[period];
    for (const auto& path : paths) {
        std::ifstream file(path);
        if (!file.is_open()) continue;

        std::string dataStr;
        for (int i = 0; i <= target_line; ++i) {
            if (!std::getline(file, dataStr)) {
                dataStr.clear();
                break;
            }
        }
        file.close();

        if (!dataStr.empty()) {
            return split(dataStr, ';');
        }
    }

    return get_default_data(period);
}

// Store a new value and roll the aggregates forward when minute/hour/day change
bool BrokerStat::insert(const std::string& device, const std::string& sensor, const std::string& value, const struct tm& currTime) {
    if (check_value(value) == "str") return false;

    int year = currTime.tm_year + 1900;
    int month = currTime.tm_mon + 1;
    int day = currTime.tm_mday;
    int hour = currTime.tm_hour;
    int minute = currTime.tm_min;
    int wday = currTime.tm_wday;
    int tday = currTime.tm_yday;
    int week = get_curr_week(wday, tday);

    std::string path = "/db/" + device + "." + sensor + ".stat";
    std::string backup = "/backup/" + device + "." + sensor + ".stat";

    std::vector<std::string> updated, minutes, hours, days, weeks, months;

    // Load existing statistics: /db first, then /backup, otherwise start fresh
    if (!load_stat_file(path, updated, minutes, hours, days, weeks, months)) {
        if (load_stat_file(backup, updated, minutes, hours, days, weeks, months)) {
            ESP_LOGW(TAG, "Restored stat from backup: %s", backup.c_str());
        } else {
            ESP_LOGI(TAG, "No stat or backup found, creating new: %s", path.c_str());
            updated = {std::to_string(year), std::to_string(month), std::to_string(day), std::to_string(hour), std::to_string(minute), std::to_string(week)};
            minutes = get_default_data("minutes");
            hours = get_default_data("hours");
            days = get_default_data("days");
            weeks = get_default_data("weeks");
            months = get_default_data("months");
        }
    }

    // Bounds-safe slot updates
    if (minute < minutes.size()) minutes[minute] = value;
    if (hour < hours.size()) hours[hour] = avg_value(hours[hour], value);
    if (day < days.size()) days[day] = avg_value(days[day], value);
    if (week < weeks.size()) weeks[week] = avg_value(weeks[week], value);
    if (month < months.size()) months[month] = avg_value(months[month], value);

    // Minute changed: clear the slots between the old and the new minute
    int oldMinute = std::stoi(updated[4]);
    if (minute != oldMinute) {
        if (minute > oldMinute) {
            for (int mi = oldMinute + 1; mi < minute && mi < minutes.size(); mi++) minutes[mi] = "-";
        } else {
            for (int mi = oldMinute + 1; mi < 60 && mi < minutes.size(); mi++) minutes[mi] = "-";
            for (int mi = 0; mi < minute && mi < minutes.size(); mi++) minutes[mi] = "-";
        }
    }

    // Hour changed: finalize the previous hour as the mean of its minute slots
    int oldHour = std::stoi(updated[3]);
    if (hour != oldHour) {
        float minSum = 0; int minCnt = 60;
        for (const auto& m : minutes) {
            if (m == "-") minCnt--; else minSum += std::stof(m);
        }
        int p_hour = prev_hour(hour);
        if (minCnt > 0 && p_hour < hours.size()) {
            char buf[32]; snprintf(buf, sizeof(buf), "%.2f", minSum / minCnt);
            hours[p_hour] = buf;
        } else if (p_hour < hours.size()) {
            hours[p_hour] = "-";
        }
    }

    // Day changed: finalize the previous day as the mean of its hour slots
    int oldDay = std::stoi(updated[2]);
    bool is_new_day = (day != oldDay);
    if (is_new_day) {
        float hourSum = 0; int hourCnt = 24;
        for (const auto& hr : hours) {
            if (hr == "-") hourCnt--; else hourSum += std::stof(hr);
        }
        int p_day = prev_day(day, month, year);
        if (hourCnt > 0 && p_day < days.size()) {
            char buf[32]; snprintf(buf, sizeof(buf), "%.2f", hourSum / hourCnt);
            days[p_day] = buf;
        } else if (p_day < days.size()) {
            days[p_day] = "-";
        }
    }

    updated = {std::to_string(year), std::to_string(month), std::to_string(day), std::to_string(hour), std::to_string(minute), std::to_string(week)};

    std::string full_data = join(updated, ";") + "\n" + join(minutes, ";") + "\n" +
                            join(hours, ";") + "\n" + join(days, ";") + "\n" +
                            join(weeks, ";") + "\n" + join(months, ";") + "\n";

    std::ofstream out(path);
    if (out.is_open()) {
        out << full_data;
    }

    // Back up once a day, and on first file creation (when no backup exists yet)
    struct stat st = {0};
    if (is_new_day || stat(backup.c_str(), &st) != 0) {
        make_backup(backup, full_data);
    }

    return true;
}

// --- Chart data preparation (Shifting Area) ---

ChartData BrokerStat::get_chart_data_n_labels(const std::string& device, const std::string& sensor, const std::string& currPeriod, time_t updated_time) {
    const char* month_names[] = {"?", "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    struct tm curr_time;
    localtime_r(&updated_time, &curr_time);

    std::vector<std::string> raw_data = find(device, sensor, currPeriod);
    std::vector<int> shifted_period = get_shifted_period(currPeriod, curr_time);

    // Walk the rotated index order, skipping empty slots, and build value/label pairs
    ChartData result;
    for (int pi : shifted_period) {
        if (pi < raw_data.size() && raw_data[pi] != "-") {
            result.data.push_back(raw_data[pi]);

            if (currPeriod == "months" && pi <= 12) {
                result.labels.push_back(std::string("\"") + month_names[pi] + "\""); // JS string format
            } else {
                result.labels.push_back(std::to_string(pi));
            }
        }
    }

    return result;
}

std::vector<int> BrokerStat::get_shifted_period(const std::string& period, const struct tm& curr_time) {
    if (period == "minutes") return shifted_minutes(curr_time.tm_min);
    if (period == "hours") return shifted_hours(curr_time.tm_hour);
    if (period == "days") return shifted_days(curr_time.tm_mday, curr_time.tm_mon + 1, curr_time.tm_year + 1900);
    if (period == "weeks") return shifted_weeks(get_curr_week(curr_time.tm_wday, curr_time.tm_yday));
    if (period == "months") return shifted_months(curr_time.tm_mon + 1);
    return {};
}

std::vector<int> BrokerStat::shifted_minutes(int minute) {
    std::vector<int> items;
    for (int i = minute + 1; i < 60; i++) items.push_back(i);
    for (int i = 0; i <= minute; i++) items.push_back(i);
    return items;
}

std::vector<int> BrokerStat::shifted_hours(int hour) {
    std::vector<int> items;
    for (int i = hour + 1; i < 24; i++) items.push_back(i);
    for (int i = 0; i <= hour; i++) items.push_back(i);
    return items;
}

std::vector<int> BrokerStat::shifted_days(int day, int month, int year) {
    std::vector<int> items;
    int pMonth = prev_month(month);
    int prevLastDay = days_in_month(pMonth, year);
    for (int i = day + 1; i <= prevLastDay; i++) items.push_back(i);
    for (int i = 1; i <= day; i++) items.push_back(i);
    return items;
}

std::vector<int> BrokerStat::shifted_weeks(int week) {
    std::vector<int> items;
    for (int i = week + 1; i <= 52; i++) items.push_back(i);
    for (int i = 1; i <= week; i++) items.push_back(i);
    return items;
}

std::vector<int> BrokerStat::shifted_months(int month) {
    std::vector<int> items;
    for (int i = month + 1; i <= 12; i++) items.push_back(i);
    for (int i = 1; i <= month; i++) items.push_back(i);
    return items;
}

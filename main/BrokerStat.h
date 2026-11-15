#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <time.h>

struct ChartData {
    std::vector<std::string> data;
    std::vector<std::string> labels;
};

class BrokerStat {
private:
    std::unordered_map<std::string, int> periods;

    // Вспомогательные методы
    std::vector<std::string> split(const std::string& str, char delimiter);
    std::string join(const std::vector<std::string>& vec, const std::string& delimiter);
    
    // Работа с файлами
    void make_backup(const std::string& path, const std::string& data);
    std::vector<std::string> get_default_data(const std::string& period);
    
    // Календарная математика
    int get_curr_week(int wday, int tday);
    std::string avg_value(const std::string& old_value, const std::string& new_value);
    int prev_hour(int hour);
    int days_in_month(int month, int year);
    int prev_day(int day, int month, int year);
    int has_hi_day(int year);
    int prev_month(int month);
    int prev_week(int week);
    std::vector<int> prev_week_days(int wday, int day, int month, int year);
    
    // Сдвиги периодов (Shifting Area)
    std::vector<int> get_shifted_period(const std::string& period, const struct tm& curr_time);
    std::vector<int> shifted_minutes(int minute);
    std::vector<int> shifted_hours(int hour);
    std::vector<int> shifted_days(int day, int month, int year);
    std::vector<int> shifted_weeks(int week);
    std::vector<int> shifted_months(int month);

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

    // Возвращает массив данных для графика (для BrokerView)
    ChartData get_chart_data_n_labels(const std::string& device, const std::string& sensor, const std::string& currPeriod, time_t updated_time);

    // Загрузка одной строки данных из файла статистики
    std::vector<std::string> find(const std::string& device, const std::string& sensor, const std::string& period);

    // Основной метод сохранения и агрегации (Вызывается из BrokerController)
    bool insert(const std::string& device, const std::string& sensor, const std::string& value, const struct tm& curr_time);

    static bool is_valid_period(const std::string& period);
};
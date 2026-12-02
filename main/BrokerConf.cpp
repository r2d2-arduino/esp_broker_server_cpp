#include "BrokerConf.h"
#include "esp_log.h"

#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstdlib>

static const char* TAG = "BrokerConf";

// Static cache definition
std::unordered_map<std::string, std::unordered_map<std::string, SensorParams>> BrokerConf::paramList;

int BrokerConf::parse_int_safe(const std::string& str, int default_val) {
    if (str.empty()) return default_val;
    char* endptr = nullptr;
    long val = std::strtol(str.c_str(), &endptr, 10);
    if (endptr == str.c_str()) {
        return default_val;
    }
    return static_cast<int>(val);
}

void BrokerConf::apply_key_value(SensorParams& params, const std::string& key, const std::string& val) {
    if (key == "name") {
        params.name = val;
    } else if (key == "unit") {
        params.unit = val;
    } else if (key == "min") {
        params.min = parse_int_safe(val, 0);
    } else if (key == "max") {
        params.max = parse_int_safe(val, 100);
    } else if (key == "revert") {
        params.revert = parse_int_safe(val, 0);
    } else if (key == "accuracy") {
        params.accuracy = parse_int_safe(val, 1);
    } else if (key == "type") {
        params.type = val.empty() ? "default" : val;
    } else if (key == "link") {
        params.link = val;
    }
}

SensorParams BrokerConf::getParams(const std::string& device, const std::string& sensor) {
    SensorParams params = getFromList(device, sensor);

    if (params.type.empty()) {
        params.type = "default";
    }
    if (params.name.empty()) {
        params.name = sensor;
    }

    return params;
}

// Write the serialized config to /db and mirror it into /backup
void BrokerConf::insert2DB(const std::string& device, const std::string& sensor, const std::string& params_str) {
    std::string fname = "/db/" + device + "." + sensor + ".conf";
    std::ofstream file(fname);
    if (file.is_open()) {
        file << params_str;
        file.close();
    } else {
        ESP_LOGE(TAG, "Failed to write config: %s", fname.c_str());
    }

    std::string backup_fname = "/backup/" + device + "." + sensor + ".conf";
    std::ofstream backup_file(backup_fname);
    if (backup_file.is_open()) {
        backup_file << params_str;
        backup_file.close();
    } else {
        ESP_LOGE(TAG, "Failed to write config backup: %s", backup_fname.c_str());
    }
}

void BrokerConf::deleteFromDB(const std::string& device, const std::string& sensor) {
    std::string fname = "/db/" + device + "." + sensor + ".conf";
    if (std::remove(fname.c_str()) != 0) {
        ESP_LOGW(TAG, "No conf found to delete: %s", fname.c_str());
    }

    // Remove the backup too, so a deleted sensor is not restored after reboot
    std::string backup_fname = "/backup/" + device + "." + sensor + ".conf";
    std::remove(backup_fname.c_str());
}

// Load a config from /db; fall back to /backup when the primary file is missing or empty
SensorParams BrokerConf::getFromDB(const std::string& device, const std::string& sensor) {
    SensorParams params;
    params.name = sensor;

    std::string fname = "/db/" + device + "." + sensor + ".conf";
    std::string backup_fname = "/backup/" + device + "." + sensor + ".conf";
    std::string data_str;

    // Read the primary config file
    std::ifstream file(fname);
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        data_str = ss.str();
        file.close();
    }

    // If the /db file is missing or empty, try to restore it from /backup
    if (data_str.empty()) {
        std::ifstream backup_file(backup_fname);
        if (backup_file.is_open()) {
            std::ostringstream ss;
            ss << backup_file.rdbuf();
            data_str = ss.str();
            backup_file.close();

            if (!data_str.empty()) {
                ESP_LOGW(TAG, "Restoring config from backup: %s", backup_fname.c_str());
                std::ofstream restore_file(fname);
                if (restore_file.is_open()) {
                    restore_file << data_str;
                    restore_file.close();
                }
            }
        }
    }

    if (data_str.empty()) {
        return params; // No backup either — keep the defaults
    }

    // Parse the "key=value&key=value" serialization
    std::istringstream stream(data_str);
    std::string pair;
    while (std::getline(stream, pair, '&')) {
        size_t eq_pos = pair.find('=');
        if (eq_pos != std::string::npos) {
            std::string key = pair.substr(0, eq_pos);
            std::string val = pair.substr(eq_pos + 1);
            apply_key_value(params, key, val);
        }
    }

    if (params.name.empty()) {
        params.name = sensor;
    }

    return params;
}

void BrokerConf::add2List(const std::string& device, const std::string& sensor, const SensorParams& params) {
    paramList[device][sensor] = params;
}

void BrokerConf::removeFromList(const std::string& device, const std::string& sensor) {
    auto dev_it = paramList.find(device);
    if (dev_it != paramList.end()) {
        dev_it->second.erase(sensor);
        if (dev_it->second.empty()) {
            paramList.erase(dev_it);
        }
    }
}

// Cache lookup; on a miss load the config from disk and populate the cache
SensorParams BrokerConf::getFromList(const std::string& device, const std::string& sensor) {
    auto dev_it = paramList.find(device);
    if (dev_it != paramList.end()) {
        auto sen_it = dev_it->second.find(sensor);
        if (sen_it != dev_it->second.end()) {
            return sen_it->second;
        }
    }

    SensorParams params = getFromDB(device, sensor);
    add2List(device, sensor, params);
    return params;
}

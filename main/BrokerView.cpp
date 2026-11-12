#include "BrokerView.h"
#include "BrokerConf.h"
#include "BrokerStat.h"

#include <sstream>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <algorithm>

// ======== ВСПОМОГАТЕЛЬНЫЕ МЕТОДЫ ========

std::string BrokerView::format_time(time_t updated) {
    struct tm currTime;
    localtime_r(&updated, &currTime);

    char buf[16];
    snprintf(buf, sizeof(buf), "%d:%02d:%02d",
             currTime.tm_hour, currTime.tm_min, currTime.tm_sec);
    return std::string(buf);
}

std::string BrokerView::to_upper(const std::string& str) {
    std::string res = str;
    std::transform(res.begin(), res.end(), res.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return res;
}

std::string BrokerView::join_strings(const std::vector<std::string>& items, const std::string& delimiter) {
    std::ostringstream oss;
    for (size_t i = 0; i < items.size(); ++i) {
        oss << items[i];
        if (i + 1 < items.size()) {
            oss << delimiter;
        }
    }
    return oss.str();
}

bool BrokerView::is_numeric(const std::string& str, double& out_val) {
    if (str.empty()) return false;
    char* endptr = nullptr;
    out_val = std::strtod(str.c_str(), &endptr);
    return (endptr != str.c_str() && *endptr == '\0');
}

// ======== ГЕНЕРАЦИЯ HTML-СТРАНИЦ ========

std::string BrokerView::pageMain(const DeviceMap& brokList) {
    std::ostringstream html;

    html << R"(<!DOCTYPE html><html lang="en"><head><meta charset="UTF-8"><title>ESP-BROKER</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="stylesheet" type="text/css" href="/style.css" />
<script src="/main.js"></script>
</head><body>
<h1>ESP-BROKER<a class="btn add" href="/add">+</a></h1>
<table><tr><th>Device</th><th>Sensor</th><th>Value</th><th>Time</th></tr>)";

    for (const auto& [device, sensors] : brokList) {
        size_t csen = sensors.size();

        for (const auto& [sensor, sdata] : sensors) {
            const std::string& value = sdata.value;
            time_t updated = sdata.updated;
            SensorParams params = BrokerConf::getParams(device, sensor);

            html << "<tr>";

            // Колонка устройства (объединяется по вертикали через rowspan)
            if (csen > 0) {
                if (device == "broker") {
                    html << "<td rowspan='" << csen << "'>" << device << "</td>";
                } else {
                    html << "<td rowspan='" << csen << "'> <a class='btn' href = '/"
                         << device << "'>" << device << "</a></td> ";
                }
                csen = 0;
            }

            // Колонка датчика
            if (device == "broker") {
                if (sensor == "date") {
                    html << "<td><a class='btn' href='/synchronize'>" << sensor << "</a></td>";
                } else {
                    html << "<td>" << sensor << "</td>";
                }
            } else if (params.type == "text") {
                html << "<td>" << sensor << "</td>";
            } else if (params.type == "photo") {
                html << "<td><a class='btn' href='" << params.link << "'>" << sensor << "</a></td>";
            } else {
                html << "<td><a class='btn' href='/" << device << "/" << sensor << "'>" << sensor << "</a></td>";
            }

            // Колонка значения
            if (params.type == "switch") {
                const char* checked = (value == "1") ? "checked" : "";
                html << "<td><form><label class=\"toggle\"><input title=\"" << params.name
                     << "\" id=\"" << device << "&" << sensor
                     << "\" onchange=\"chkclk(event)\" value=\"" << value << "\" " << checked
                     << " class=\"toggle-checkbox\" type=\"checkbox\"><div class=\"toggle-switch\"></div></label></form></td>";
            } else if (params.type == "photo") {
                html << "<td>🖼🖌</td>";
            } else if (params.type == "text") {
                html << "<td>" << value << "</td>";
            } else {
                html << "<td><form><input type=\"text\" class=\"val\" title=\"" << params.name
                     << "\" id=\"" << device << "&" << sensor
                     << "\" onkeypress=\"update(event)\" value=\"" << value << "\" /></form></td>";
            }

            // Колонка времени обновления
            html << "<td>" << format_time(updated) << "</td></tr>";
        }
    }

    html << "</table></body></html>";
    return html.str();
}

std::string BrokerView::pageDevice(const DeviceMap& brokList, const std::string& device) {
    std::ostringstream html;

    html << "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\"><title>"
         << to_upper(device) << "</title>"
         << R"(<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="stylesheet" type="text/css" href="/style.css" />
<script src="/main.js"></script>
</head><body>
<h1><a href='/'>Top</a> / )" << device
         << "<a class='btn add' href='/add?device=" << device << "'>+</a></h1>";

    auto dev_it = brokList.find(device);
    if (dev_it != brokList.end()) {
        for (const auto& [sensor, sdata] : dev_it->second) {
            double value = 0.0;
            if (!sdata.value.empty()) {
                if (!is_numeric(sdata.value, value)) {
                    value = 1.0; // Строковое непустое значение интерпретируется как 1
                }
            }

            SensorParams params = BrokerConf::getParams(device, sensor);
            std::string rv = (params.revert != 0) ? "revert" : "";
            std::string unit = !params.unit.empty() ? "(" + params.unit + ")" : "";

            if (params.type == "switch") {
                const char* checked = (value > 0.0) ? "checked" : "";
                html << "<div class=\"sensor switch\"><form><label class=\"toggle big\"><input id=\""
                     << device << "&" << sensor << "\" onchange=\"chkclk(event)\" value=\""
                     << sdata.value << "\" " << checked
                     << " class=\"toggle-checkbox\" type=\"checkbox\"><div class=\"toggle-switch\"></div></label>"
                     << "<div class=\"toggle-label\">" << params.name << " " << unit
                     << "<a class=\"edit-icon\" href=\"/" << device << "/" << sensor
                     << "/edit\">✎</a></div></form></div>";
            } else if (params.type == "photo") {
                html << "<div class=\"sensor photo\"><img src=\"" << params
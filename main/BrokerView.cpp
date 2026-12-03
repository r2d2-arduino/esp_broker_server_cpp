#include "BrokerView.h"
#include "BrokerConf.h"
#include "BrokerStat.h"
#include "BrokerLog.h"

#include <sstream>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <algorithm>

// ======== HELPER METHODS ========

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

// ======== HTML PAGE GENERATION ========

std::string BrokerView::pageMain(const DeviceMap& brokList,
                                const std::vector<Subscriber>& subscribers) {
    std::ostringstream html;

    html << R"(<!DOCTYPE html><html lang="en"><head><meta charset="UTF-8"><title>ESP-BROKER</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="stylesheet" type="text/css" href="/style.css" />
<script src="/main.js"></script>
</head><body>
<h1>ESP-BROKER<a class="btn add" href="/add">+</a><a href="/export" class="export" title="Backup DB">⇩</a></h1>
<table><tr><th>Device</th><th>Sensor</th><th>Value</th><th>Time</th></tr>)";

    // One table row per sensor; the device cell spans all of its sensors
    for (const auto& [device, sensors] : brokList) {
        size_t csen = sensors.size();

        for (const auto& [sensor, sdata] : sensors) {
            const std::string& value = sdata.value;
            time_t updated = sdata.updated;
            SensorParams params = BrokerConf::getParams(device, sensor);

            html << "<tr>";

            // Device column (merged vertically via rowspan)
            if (csen > 0) {
                if (device == "broker") {
                    html << "<td rowspan='" << csen << "'>" << device << "</td>";
                } else {
                    html << "<td rowspan='" << csen << "'> <a class='btn' href = '/"
                         << device << "'>" << device << "</a></td> ";
                }
                csen = 0;
            }

            // Sensor column: link style depends on the sensor type
            if (device == "broker") {
                if (sensor == "date") {
                    html << "<td><a class='btn' href='/synchronize'>sync</a></td>";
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

            // Value column: toggle, photo placeholder, plain text or editable input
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

            // Last update time column
            html << "<td>" << format_time(updated) << "</td></tr>";
        }
    }
    html << "</table>";

    // Subscribers table (shown only when there are active subscriptions)
    if (!subscribers.empty()) {
        html << "<h2>Subscribers</h2>"
             << "<table><tr><th>Client IP</th><th>Device</th><th>Sensor</th><th>Time</th></tr>";

        for (const auto& sub : subscribers) {
            html << "<tr>"
                 << "<td>" << sub.ip << "</td>"
                 << "<td>" << sub.device << "</td>"
                 << "<td>" << sub.sensor << "</td>"
                 << "<td>" << format_time(sub.connected_at) << "</td>"
                 << "</tr>";
        }
        html << "</table>";
    }

    html << BrokerLog::get_html();

    html << "</body></html>";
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
        // Render one widget per sensor according to its configured type
        for (const auto& [sensor, sdata] : dev_it->second) {
            double value = 0.0;
            if (!sdata.value.empty()) {
                if (!is_numeric(sdata.value, value)) {
                    value = 1.0; // A non-empty string value is interpreted as 1
                }
            }

            SensorParams params = BrokerConf::getParams(device, sensor);
            std::string rv = (params.revert != 0) ? "revert" : "";
            std::string unit = !params.unit.empty() ? "(" + params.unit + ")" : "";

            if (params.type == "switch") {
                // Toggle switch widget
                const char* checked = (value > 0.0) ? "checked" : "";
                html << "<div class=\"sensor switch\"><form><label class=\"toggle big\"><input id=\""
                     << device << "&" << sensor << "\" onchange=\"chkclk(event)\" value=\""
                     << sdata.value << "\" " << checked
                     << " class=\"toggle-checkbox\" type=\"checkbox\"><div class=\"toggle-switch\"></div></label>"
                     << "<div class=\"toggle-label\">" << params.name << " " << unit
                     << "<a class=\"edit-icon\" href=\"/" << device << "/" << sensor
                     << "/edit\">✎</a></div></form></div>";
            } else if (params.type == "photo") {
                // Photo widget with auto-refreshing image source
                html << "<div class=\"sensor photo\"><img src=\"" << params.link
                     << "\" name=\"myCam\" onload=\"refreshSrc(this)\">"
                     << "<div class=\"toggle-label\">" << params.name << " " << unit
                     << "<a class=\"edit-icon\" href=\"/" << device << "/" << sensor
                     << "/edit\">✎</a></div></div>";
            } else if (params.type == "text") {
                // Plain text widget
                html << "<div class=\"sensor text\"><div class=\"bigval bord\">" << sdata.value << "</div>"
                     << "<div class=\"toggle-label\">" << params.name << " " << unit
                     << "<a class=\"edit-icon\" href=\"/" << device << "/" << sensor
                     << "/edit\">✎</a></div></div>";
            } else {
                // Speedometer / gauge widget: map the value onto a 180-degree needle
                int range = params.max - params.min;
                double deg = (range != 0) ? ((value - params.min) / static_cast<double>(range)) * 180.0 : 0.0;

                char deg_buf[32];
                snprintf(deg_buf, sizeof(deg_buf), "%.2f", deg);

                char val_buf[32];
                int acc = std::max(0, std::min(params.accuracy, 6));
                snprintf(val_buf, sizeof(val_buf), "%.*f", acc, value);

                html << "<div class=\"sensor speedometer\"><a href=\"/" << device << "/" << sensor
                     << "\" class=\"gauge-wrapper\">"
                     << "<div class=\"gauge four\"><div class=\"slice-colors " << rv << "\">"
                     << R"(<div class="st slice-item"></div>
<div class="st slice-item"></div>
<div class="st slice-item"></div>
<div class="st slice-item"></div>
</div>)"
                     << "<div class=\"needle\" style=\"transform: rotate(" << deg_buf << "deg);\"></div>"
                     << "<div class=\"gauge-center\"><div class=\"number\">" << val_buf << "</div></div></div></a>"
                     << "<div class=\"label\">" << params.name << " " << unit
                     << "<a class=\"edit-icon\" href=\"/" << device << "/" << sensor
                     << "/edit\">✎</a></div></div>";
            }
        }
    }

    html << "</body></html>";
    return html.str();
}

std::string BrokerView::pageChart(const std::string& device, const std::string& sensor,
                                  time_t updated, const std::string& currPeriod) {
    SensorParams params = BrokerConf::getParams(device, sensor);

    // Load the aggregated series and rotated labels for the selected period
    BrokerStat stat_engine;
    ChartData stat = stat_engine.get_chart_data_n_labels(device, sensor, currPeriod, updated);

    std::string period_suffix = !currPeriod.empty()
                                    ? currPeriod.substr(0, currPeriod.size() - 1)
                                    : "";

    std::ostringstream html;
    html << "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\"><title>"
         << to_upper(sensor) << " : " << to_upper(currPeriod) << "</title>"
         << R"(<meta name="viewport" content="width=device-width, initial-scale=1">
<script src="/micro-graph.min.gz.js"></script>
<link rel="stylesheet" type="text/css" href="/style.css" />
</head><body>
<h1><a href='/'>Top</a> / <a href='/)" << device << "'>" << device << "</a> / " << sensor << "</h1><div>";

    // Period selector: the active period is a disabled button, the rest are links
    const char* all_periods[] = {"minutes", "hours", "days", "weeks", "months"};
    for (const char* period : all_periods) {
        if (currPeriod == period) {
            html << "<div class='disbtn'>" << period << "</div>";
        } else {
            html << " <a class='btn' href = '/" << device << "/" << sensor << "/" << period << "'>"
                 << period << "</a> ";
        }
    }

    // Embed the chart data and instantiate MicroGraph on the canvas
    html << R"(<canvas id="chart"></canvas>
<script>
const data = {
    title: ")" << params.name << R"(",
    xScale: [{ suffix: " )" << period_suffix << R"(", labels: [)" << join_strings(stat.labels, ", ") << R"(] }],
    yScale: [{ suffix: " )" << params.unit << R"(", start: )" << params.min << ", end: " << params.max << R"(}],
    values: [ [)" << join_strings(stat.data, ", ") << R"(] ],
    names: [")" << sensor << R"("],
    colors: ['#743ee2'],
    height: 300,
    gradient: [1],
};
const chart = new MicroGraph('chart', data);
</script>
</body></html>)";

    return html.str();
}

std::string BrokerView::pageEditSensor(const std::string& device, const std::string& sensor) {
    SensorParams params = BrokerConf::getParams(device, sensor);

    // Edit form: type radios, name/unit, chart min/max, accuracy, revert,
    // photo link, plus Delete and Save buttons. POSTs back to the same URL.
    std::ostringstream html;
    html << "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\"><title>Edit "
         << to_upper(sensor) << "</title>"
         << R"(<meta name="viewport" content="width=device-width, initial-scale=1">
<script src="/main.js"></script>
<link rel="stylesheet" type="text/css" href="/style.css" />
</head><body>
<h1><a href='/'>Top</a> / <a href='/)" << device << "'>" << device << "</a> / " << sensor << "</h1><div>"
         << "<form class=\"edit\" action=\"/" << device << "/" << sensor << "/edit\" method=\"post\">"
         << "<div class=\"frow\"><label>Type:</label>"
         << "<input type=\"radio\" name=\"type\" id=\"type0\" " << (params.type == "default" ? "checked" : "") << " value=\"default\"/><label for=\"type0\" >Default</label>"
         << "<input type=\"radio\" name=\"type\" id=\"type1\" " << (params.type == "switch" ? "checked" : "") << " value=\"switch\" /><label for=\"type1\" >Switch</label>"
         << "<input type=\"radio\" name=\"type\" id=\"type2\" " << (params.type == "photo" ? "checked" : "") << " value=\"photo\" /><label for=\"type2\" >Photo</label>"
         << "<input type=\"radio\" name=\"type\" id=\"type3\" " << (params.type == "text" ? "checked" : "") << " value=\"text\" /><label for=\"type3\" >Text</label></div>"

         << "<div class=\"frow\"><label for=\"name\" >Name: </label>"
         << "<input title=\"Name of sensor\" placeholder=\"Label of sensor\" type=\"text\" id=\"name\" name=\"name\" value=\"" << params.name << "\" maxlength=12 /></div>"

         << "<div class=\"frow\"><label for=\"unit\" >Unit: </label>"
         << "<input title=\"Unit of sensor\" placeholder=\"Unit of sensor\" type=\"text\" id=\"unit\" name=\"unit\" value=\"" << params.unit << "\" maxlength=6 /></div>"

         << "<div class=\"frow\"><label for=\"min\" >Min: </label>"
         << "<input title=\"Min value in chart\" placeholder=\"Min value in chart\" type=\"number\" id=\"min\" name=\"min\" value=\"" << params.min << "\" /></div>"

         << "<div class=\"frow\"><label for=\"max\" >Max: </label>"
         << "<input title=\"Max value in chart\" placeholder=\"Max value in chart\" type=\"number\" id=\"max\" name=\"max\" value=\"" << params.max << "\" /></div>"

         << "<div class=\"frow\"><label for=\"accuracy\" >Accuracy: </label>"
         << "<input title=\"Accuracy of value\" placeholder=\"0..4\" type=\"number\" id=\"accuracy\" name=\"accuracy\" value=\"" << params.accuracy << "\" maxlength=1 min=0 max=4 /></div>"

         << "<div class=\"frow\"><label>Revertion:</label>"
         << "<input type=\"radio\" name=\"revert\" id=\"revert0\" " << (params.revert == 0 ? "checked" : "") << " value=\"0\"/><label for=\"revert0\" >min to Max</label>"
         << "<input type=\"radio\" name=\"revert\" id=\"revert1\" " << (params.revert == 1 ? "checked" : "") << " value=\"1\" /><label for=\"revert1\" >Max to min</label></div>"

         << "<div class=\"frow\"><label for=\"link\" >Link: </label>"
         << "<input title=\"Link of device\" placeholder=\"Link of device\" type=\"text\" id=\"link\" name=\"link\" value=\"" << params.link << "\" maxlength=250 /></div>"

         << "<input class=\"btn del\" type=\"button\" id=\"" << device << "&" << sensor
         << "\" onclick=\"delSensor(this)\" value=\"Delete\" /><input class=\"btn save\" type=\"submit\" value=\"Save\" /></form>"
         << "</div></body></html>";

    return html.str();
}

std::string BrokerView::pageAddSensor(const std::string& device) {
    std::ostringstream html;
    html << R"(<!DOCTYPE html><html lang="en"><head><meta charset="UTF-8"><title>Add sensor</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<script src="/main.js"></script>
<link rel="stylesheet" type="text/css" href="/style.css" />
</head><body>
<h1><a href='/'>Top</a> / Add new sensor</h1><div>
<form class="edit" action="/" method="post">
<div class="frow"><label for="device" >Device: </label>
<input title="Name of device" placeholder="Name of device" type="text" id="device" name="device" value=")" << device << R"(" maxlength=12 /></div>
<div class="frow"><label for="sensor" >Sensor: </label>
<input title="Name of sensor" placeholder="Name of sensor" type="text" id="sensor" name="sensor" value="" maxlength=12 /></div>
<div class="frow"><label for="value" >Value: </label>
<input title="Initial value" placeholder="Initial value" type="text" id="value" name="value" value="0" maxlength=6 /></div>
<input class="btn save" type="submit" value="Save" /></form>
</div></body></html>)";

    return html.str();
}

#include "BrokerLog.h"

#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <ctime>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

namespace {
    constexpr size_t MAX_LOG_ENTRIES = 15;
    constexpr size_t MAX_LOG_LEN = 192;

    struct LogEntry {
        char level; // 'E' or 'W'
        char text[MAX_LOG_LEN];
    };

    LogEntry ring_buf[MAX_LOG_ENTRIES];
    size_t head_idx = 0;
    size_t total_count = 0;

    // Line assembly buffer (vprintf may deliver a single line in several calls)
    char line_buf[MAX_LOG_LEN];
    size_t line_len = 0;
    char current_level = 0;
    bool at_line_start = true;
    bool in_ansi = false;

    portMUX_TYPE log_mux = portMUX_INITIALIZER_UNLOCKED;
    vprintf_like_t orig_vprintf = nullptr;

    std::string escape_html(const char* src) {
        std::string out;
        out.reserve(std::strlen(src));
        for (const char* p = src; *p; ++p) {
            switch (*p) {
                case '&': out += "&"; break;
                case '<': out += "<"; break;
                case '>': out += ">"; break;
                case '"': out += "\""; break;
                default:  out += *p; break;
            }
        }
        return out;
    }

    // Log hook: forwards everything to the UART console, then scans the text
    // for complete E/W lines and stores them in the ring buffer
    int custom_vprintf(const char* fmt, va_list args) {
        // Always forward to the standard UART console first
        va_list args_copy;
        va_copy(args_copy, args);
        int ret = orig_vprintf ? orig_vprintf(fmt, args_copy) : vprintf(fmt, args_copy);
        va_end(args_copy);

        // Ignore calls made from interrupt context (ISR)
        if (xPortInIsrContext()) {
            return ret;
        }

        char raw[256];
        int len = vsnprintf(raw, sizeof(raw), fmt, args);
        if (len <= 0) return ret;

        // Prepare the timestamp prefix in case a new E/W line starts here
        time_t now;
        time(&now);
        struct tm ti;
        localtime_r(&now, &ti);

        char time_prefix[28];
        if (ti.tm_year + 1900 > 2020) {
            snprintf(time_prefix, sizeof(time_prefix), "[%02d.%02d %02d:%02d:%02d] ",
                     ti.tm_mday, ti.tm_mon + 1, ti.tm_hour, ti.tm_min, ti.tm_sec);
        } else {
            snprintf(time_prefix, sizeof(time_prefix), "[up %lus] ",
                     static_cast<unsigned long>(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
        }

        portENTER_CRITICAL(&log_mux);

        // Character-by-character scan: strip ANSI colors, detect line level,
        // commit completed E/W lines into the ring buffer on '\n'
        for (int i = 0; i < len && raw[i] != '\0'; ++i) {
            char c = raw[i];

            // Filter ANSI sequences like "\033[0;33m" anywhere in the line
            if (in_ansi) {
                if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                    in_ansi = false;
                }
                continue;
            }
            if (c == '\033') {
                in_ansi = true;
                continue;
            }
            if (c == '\r') {
                continue;
            }

            // On '\n' commit the assembled line into the ring buffer
            if (c == '\n') {
                if ((current_level == 'E' || current_level == 'W') && line_len > 0) {
                    line_buf[line_len] = '\0';
                    ring_buf[head_idx].level = current_level;
                    std::memcpy(ring_buf[head_idx].text, line_buf, line_len + 1);
                    head_idx = (head_idx + 1) % MAX_LOG_ENTRIES;
                    if (total_count < MAX_LOG_ENTRIES) {
                        total_count++;
                    }
                }
                line_len = 0;
                current_level = 0;
                at_line_start = true;
                in_ansi = false;
                continue;
            }

            if (at_line_start) {
                at_line_start = false;
                // Detect the ESP-IDF header format: "E (" or "W ("
                if ((c == 'E' || c == 'W') && raw[i + 1] == ' ' && raw[i + 2] == '(') {
                    current_level = c;
                    size_t plen = std::strlen(time_prefix);
                    if (plen < MAX_LOG_LEN - 1) {
                        std::memcpy(line_buf, time_prefix, plen);
                        line_len = plen;
                    }
                    if (line_len < MAX_LOG_LEN - 1) {
                        line_buf[line_len++] = c;
                    }
                } else {
                    current_level = 0;
                }
            } else if (current_level == 'E' || current_level == 'W') {
                if (line_len < MAX_LOG_LEN - 1) {
                    line_buf[line_len++] = c;
                }
            }
        }

        portEXIT_CRITICAL(&log_mux);
        return ret;
    }
} // namespace

void BrokerLog::init() {
    if (!orig_vprintf) {
        orig_vprintf = esp_log_set_vprintf(custom_vprintf);
    }
}

void BrokerLog::clear() {
    portENTER_CRITICAL(&log_mux);
    head_idx = 0;
    total_count = 0;
    line_len = 0;
    current_level = 0;
    at_line_start = true;
    in_ansi = false;
    portEXIT_CRITICAL(&log_mux);
}

std::string BrokerLog::get_html() {
    LogEntry snapshot[MAX_LOG_ENTRIES];
    size_t count = 0;
    size_t start = 0;

    // Copy the ring buffer under the lock so rendering stays lock-free
    portENTER_CRITICAL(&log_mux);
    count = total_count;
    start = (total_count < MAX_LOG_ENTRIES) ? 0 : head_idx;
    for (size_t i = 0; i < count; ++i) {
        snapshot[i] = ring_buf[(start + i) % MAX_LOG_ENTRIES];
    }
    portEXIT_CRITICAL(&log_mux);

    if (count == 0) {
        return "";
    }

    // Render newest entries first, errors in red and warnings in orange
    std::string html = "<div class=\"sys-log\" style=\"margin-top:16px;padding:8px;border:1px solid #888;font-family:monospace;font-size:12px;\">";
    html += "<div style=\"display:flex;justify-content:space-between;margin-bottom:6px;\">";
    html += "<strong>System Log (" + std::to_string(count) + ")</strong>";
    html += "<a href=\"/clear_log\">[Clear]</a></div>";

    for (size_t i = count; i > 0; --i) {
        const auto& entry = snapshot[i - 1];
        const char* color = (entry.level == 'E') ? "#d32f2f" : "#ed6c02";
        html += "<div style=\"color:" + std::string(color) + ";margin:2px 0;word-break:break-all;\">";
        html += escape_html(entry.text);
        html += "</div>";
    }

    html += "</div>";
    return html;
}

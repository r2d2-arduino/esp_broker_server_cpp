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
    constexpr size_t MAX_LOG_LEN = 128;

    struct LogEntry {
        char level; // 'E' или 'W'
        char text[MAX_LOG_LEN];
    };

    LogEntry ring_buf[MAX_LOG_ENTRIES];
    size_t head_idx = 0;
    size_t total_count = 0;

    portMUX_TYPE log_mux = portMUX_INITIALIZER_UNLOCKED;
    vprintf_like_t orig_vprintf = nullptr;

    // Пропускает ANSI-цвета ESP-IDF вида "\033[0;31m"
    const char* skip_ansi(const char* s) {
        if (s[0] == '\033' && s[1] == '[') {
            const char* m = std::strchr(s + 2, 'm');
            if (m) return m + 1;
        }
        return s;
    }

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

    int custom_vprintf(const char* fmt, va_list args) {
        // Сначала всегда выводим в стандартную UART-консоль
        va_list args_copy;
        va_copy(args_copy, args);
        int ret = orig_vprintf ? orig_vprintf(fmt, args_copy) : vprintf(fmt, args_copy);
        va_end(args_copy);

        // Игнорируем вызовы из прерываний (ISR)
        if (xPortInIsrContext()) {
            return ret;
        }

        char raw[192];
        int len = vsnprintf(raw, sizeof(raw), fmt, args);
        if (len <= 0) return ret;

        const char* clean = skip_ansi(raw);
        char lvl = clean[0];

        // Сохраняем только ошибки (E) и предупреждения (W)
        if (lvl != 'E' && lvl != 'W') {
            return ret;
        }

        // Формируем метку времени (реальную дату или секунды с момента старта)
        time_t now;
        time(&now);
        struct tm ti;
        localtime_r(&now, &ti);

        char time_prefix[24];
        if (ti.tm_year + 1900 > 2020) {
            snprintf(time_prefix, sizeof(time_prefix), "%02d.%02d %02d:%02d:%02d",
                     ti.tm_mday, ti.tm_mon + 1, ti.tm_hour, ti.tm_min, ti.tm_sec);
        } else {
            snprintf(time_prefix, sizeof(time_prefix), "up %lus",
                     static_cast<unsigned long>(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000));
        }

        // Отрезаем завершающий ANSI-сброс цвета и переводы строк
        char msg_body[MAX_LOG_LEN];
        snprintf(msg_body, sizeof(msg_body), "[%s] %s", time_prefix, clean);
        char* end_ansi = std::strstr(msg_body, "\033[");
        if (end_ansi) *end_ansi = '\0';
        size_t mlen = std::strlen(msg_body);
        while (mlen > 0 && (msg_body[mlen - 1] == '\n' || msg_body[mlen - 1] == '\r')) {
            msg_body[--mlen] = '\0';
        }

        portENTER_CRITICAL(&log_mux);
        ring_buf[head_idx].level = lvl;
        std::strncpy(ring_buf[head_idx].text, msg_body, MAX_LOG_LEN - 1);
        ring_buf[head_idx].text[MAX_LOG_LEN - 1] = '\0';
        head_idx = (head_idx + 1) % MAX_LOG_ENTRIES;
        if (total_count < MAX_LOG_ENTRIES) {
            total_count++;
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
    portEXIT_CRITICAL(&log_mux);
}

std::string BrokerLog::get_html() {
    LogEntry snapshot[MAX_LOG_ENTRIES];
    size_t count = 0;
    size_t start = 0;

    portENTER_CRITICAL(&log_mux);
    count = total_count;
    start = (total_count < MAX_LOG_ENTRIES) ? 0 : head_idx;
    for (size_t i = 0; i < count; ++i) {
        snapshot[i] = ring_buf[(start + i) % MAX_LOG_ENTRIES];
    }
    portEXIT_CRITICAL(&log_mux);

    if (count == 0) {
        return ""; // Если ошибок не было — не загромождаем главную страницу
    }

    std::string html = "<div class=\"sys-log\" style=\"margin-top:16px;padding:8px;border:1px solid #888;font-family:monospace;font-size:12px;\">";
    html += "<div style=\"display:flex;justify-content:space-between;margin-bottom:6px;\">";
    html += "<strong>System Log (" + std::to_string(count) + ")</strong>";
    html += "<a href=\"/clear_log\">[Clear]</a></div>";

    // Выводим свежие ошибки сверху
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
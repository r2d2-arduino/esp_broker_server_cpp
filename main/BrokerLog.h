#pragma once

#include <string>

// Captures ESP_LOGE / ESP_LOGW output into a small ring buffer and renders it
// as an HTML block on the main page, so recent errors are visible in the web UI.
class BrokerLog {
public:
    // Install the system log hook (esp_log_set_vprintf interceptor)
    static void init();

    // Return a ready-to-embed HTML block with the error/warning journal
    static std::string get_html();

    // Clear the message buffer
    static void clear();
};

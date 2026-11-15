#pragma once

#include <string>

class BrokerLog {
public:
    // Подключает перехватчик системных логов ESP_LOGE / ESP_LOGW
    static void init();

    // Возвращает готовый HTML-блок с журналом ошибок для главной страницы
    static std::string get_html();

    // Очищает буфер сообщений
    static void clear();
};
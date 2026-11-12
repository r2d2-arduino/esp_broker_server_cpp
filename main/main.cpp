#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_spiffs.h"
#include "esp_log.h"

#include "BrokerTimer.h"
#include "BrokerStat.h"
#include "BrokerController.h"
#include "BrokerServer.h"

static const char* TAG = "Main";

static void init_nvs() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

static void init_filesystem() {
    // Монтируем раздел /db
    esp_vfs_spiffs_conf_t db_conf = {
        .base_path = "/db",
        .partition_label = "db",
        .max_files = 10,
        .format_if_mount_failed = true
    };
    esp_err_t ret = esp_vfs_spiffs_register(&db_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount /db (%s)", esp_err_to_name(ret));
    }

    // Монтируем раздел /backup
    esp_vfs_spiffs_conf_t backup_conf = {
        .base_path = "/backup",
        .partition_label = "backup",
        .max_files = 5,
        .format_if_mount_failed = true
    };
    ret = esp_vfs_spiffs_register(&backup_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount /backup (%s)", esp_err_to_name(ret));
    }

    // Монтируем раздел /web
    esp_vfs_spiffs_conf_t web_conf = {
        .base_path = "/web",
        .partition_label = "web",
        .max_files = 5,
        .format_if_mount_failed = false
    };
    ret = esp_vfs_spiffs_register(&web_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount /web (%s)", esp_err_to_name(ret));
    }
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Starting ESP-Broker...");

    // 1. Обязательная инициализация NVS для работы Wi-Fi
    init_nvs();

    // 2. Монтирование разделов /db и /backup во Flash-памяти
    init_filesystem();

    // 3. Создание основных компонентов брокера
    static BrokerTimer timer;
    static BrokerStat stat;
    static BrokerController controller(timer, stat);
    static BrokerServer server(controller);

    // 4. Запуск TCP/HTTP сервера (внутри поднимается задача FreeRTOS)
    server.start();

    ESP_LOGI(TAG, "Broker-Server started and waiting for clients.");

    // Удерживаем app_main активным, передавая управление планировщику FreeRTOS[cite: 30]
    while (true) {
        server.tick();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
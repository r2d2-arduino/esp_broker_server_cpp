#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_spiffs.h"
#include "esp_log.h"
#include "esp_littlefs.h"

#include "BrokerTimer.h"
#include "BrokerStat.h"
#include "BrokerController.h"
#include "BrokerServer.h"
#include "BrokerLog.h"

static const char* TAG = "Main";

static void init_nvs() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

static void mount_littlefs(const char* base_path, const char* partition_label) {
    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path = base_path;
    conf.partition_label = partition_label;
    conf.format_if_mount_failed = true;
    conf.dont_mount = false;

    esp_err_t ret = esp_vfs_littlefs_register(&conf);
    if (ret != ESP_OK) {
        ESP_LOGE("FS", "Failed to mount LittleFS (%s): %s", partition_label, esp_err_to_name(ret));
        return;
    }

    size_t total = 0, used = 0;
    esp_littlefs_info(partition_label, &total, &used);
    ESP_LOGI("FS", "LittleFS %s mounted: %d / %d bytes used", base_path, (int)used, (int)total);
}

static void init_filesystem() {
    mount_littlefs("/db", "db");
    mount_littlefs("/backup", "backup");

    // Монтируем раздел /web
    esp_vfs_spiffs_conf_t web_conf = {
        .base_path = "/web",
        .partition_label = "web",
        .max_files = 5,
        .format_if_mount_failed = false
    };
    esp_err_t ret = esp_vfs_spiffs_register(&web_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount /web (%s)", esp_err_to_name(ret));
    }

    // Монтируем раздел /migration
    esp_vfs_spiffs_conf_t mig_conf = {
        .base_path = "/migration",
        .partition_label = "migration",
        .max_files = 25,
        .format_if_mount_failed = true
    };
    esp_err_t mig_ret = esp_vfs_spiffs_register(&mig_conf);
    if (mig_ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount /migration (%s)", esp_err_to_name(mig_ret));
    }
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Starting ESP-Broker...");
    BrokerLog::init();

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
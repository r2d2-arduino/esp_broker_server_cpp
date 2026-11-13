#include "BrokerMigration.h"

#include <cstdio>
#include <string>
#include <dirent.h>
#include "esp_log.h"

static const char* TAG = "BrokerMigration";

bool BrokerMigration::copy_file(const char* src_path, const char* dst_path) {
    FILE* src = fopen(src_path, "rb");
    if (!src) {
        ESP_LOGE(TAG, "Failed to open source file: %s", src_path);
        return false;
    }

    FILE* dst = fopen(dst_path, "wb");
    if (!dst) {
        ESP_LOGE(TAG, "Failed to open destination file: %s", dst_path);
        fclose(src);
        return false;
    }

    char buf[512]; // Безопасный размер буфера для стека FreeRTOS
    size_t bytes_read = 0;
    bool write_ok = true;

    while ((bytes_read = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, bytes_read, dst) != bytes_read) {
            write_ok = false;
            break;
        }
    }

    if (ferror(src) || ferror(dst)) {
        write_ok = false;
    }

    fclose(src);
    fclose(dst);

    if (!write_ok) {
        ESP_LOGE(TAG, "Error copying %s -> %s", src_path, dst_path);
        remove(dst_path); // Удаляем недописанный файл в /db
        return false;
    }

    return true;
}

int BrokerMigration::run(const char* src_dir, const char* dst_dir) {
    DIR* dir = opendir(src_dir);
    if (!dir) {
        ESP_LOGW(TAG, "Migration directory %s not accessible, skipping", src_dir);
        return 0;
    }

    int migrated_count = 0;
    struct dirent* entry;

    while ((entry = readdir(dir)) != nullptr) {
        if (entry->d_type != DT_REG) continue;
        if (entry->d_name[0] == '.') continue; // Пропускаем скрытые системные файлы (.gitkeep и т.п.)

        std::string src_path = std::string(src_dir) + "/" + entry->d_name;
        std::string dst_path = std::string(dst_dir) + "/" + entry->d_name;

        if (copy_file(src_path.c_str(), dst_path.c_str())) {
            // Удаляем исходный файл из SPIFFS, чтобы не перезаписать базу при следующей перезагрузке
            if (remove(src_path.c_str()) == 0) {
                migrated_count++;
                ESP_LOGI(TAG, "Migrated and cleaned: %s", entry->d_name);
            } else {
                ESP_LOGE(TAG, "Copied %s, but failed to remove from %s", entry->d_name, src_dir);
            }
        }
    }

    closedir(dir);

    if (migrated_count > 0) {
        ESP_LOGI(TAG, "Migration complete: %d file(s) moved to %s", migrated_count, dst_dir);
    }

    return migrated_count;
}
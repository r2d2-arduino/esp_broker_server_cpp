#include "BrokerMigration.h"

#include <cstdio>
#include <string>
#include <dirent.h>
#include <cstring>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_system.h"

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

    char buf[512]; // Stack-friendly buffer size for FreeRTOS tasks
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
        remove(dst_path); // Drop the partially written file in /db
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
        if (entry->d_name[0] == '.') continue; // Skip hidden system files (.gitkeep etc.)

        std::string src_path = std::string(src_dir) + "/" + entry->d_name;
        std::string dst_path = std::string(dst_dir) + "/" + entry->d_name;

        if (copy_file(src_path.c_str(), dst_path.c_str())) {
            // Remove the source file from SPIFFS so it cannot overwrite the database on the next reboot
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

// Append a 512-byte POSIX ustar header describing one regular file
static void append_tar_header(std::string& archive, const char* filename, size_t file_size, time_t mtime) {
    char hdr[512] = {0};

    // File name (up to 99 characters)
    std::strncpy(hdr, filename, 99);

    // Permissions, UID, GID
    std::memcpy(hdr + 100, "0000644", 7);
    std::memcpy(hdr + 108, "0000000", 7);
    std::memcpy(hdr + 116, "0000000", 7);

    // File size and modification time in octal
    snprintf(hdr + 124, 12, "%011o", static_cast<unsigned int>(file_size));
    snprintf(hdr + 136, 12, "%011o", static_cast<unsigned int>(mtime));

    // The checksum field is filled with spaces before computation
    std::memset(hdr + 148, ' ', 8);
    hdr[156] = '0'; // Regular file

    // POSIX ustar signature
    std::memcpy(hdr + 257, "ustar", 6);
    std::memcpy(hdr + 263, "00", 2);

    // Header checksum computation
    unsigned int checksum = 0;
    for (int i = 0; i < 512; ++i) {
        checksum += static_cast<unsigned char>(hdr[i]);
    }
    snprintf(hdr + 148, 7, "%06o", checksum & 0777777);
    hdr[155] = ' ';

    archive.append(hdr, 512);
}

std::string BrokerMigration::export_to_tar(const char* src_dir) {
    DIR* dir = opendir(src_dir);
    if (!dir) {
        ESP_LOGE(TAG, "Failed to open %s for export", src_dir);
        return "";
    }

    // 1. Compute the exact final archive size for a single up-front allocation
    size_t total_size = 1024; // Two terminating 512-byte zero blocks
    struct dirent* entry;
    struct stat st;

    while ((entry = readdir(dir)) != nullptr) {
        if (entry->d_type != DT_REG) continue;
        if (entry->d_name[0] == '.') continue;

        std::string full_path = std::string(src_dir) + "/" + entry->d_name;
        if (stat(full_path.c_str(), &st) == 0 && st.st_size >= 0) {
            size_t fsize = static_cast<size_t>(st.st_size);
            size_t pad = (512 - (fsize % 512)) % 512;
            total_size += 512 + fsize + pad;
        }
    }

    // Check free heap (keep at least 40 KB headroom for Wi-Fi/TCP)
    size_t free_heap = esp_get_free_heap_size();
    if (total_size + 40960 > free_heap) {
        ESP_LOGE(TAG, "Not enough RAM for export: need %u bytes, free %u bytes",
                 (unsigned)total_size, (unsigned)free_heap);
        closedir(dir);
        return "";
    }

    std::string archive;
    archive.reserve(total_size);

    // 2. Pack the files into the archive
    rewinddir(dir);
    char buf[512];
    int file_count = 0;

    while ((entry = readdir(dir)) != nullptr) {
        if (entry->d_type != DT_REG) continue;
        if (entry->d_name[0] == '.') continue;

        std::string full_path = std::string(src_dir) + "/" + entry->d_name;
        if (stat(full_path.c_str(), &st) != 0 || st.st_size < 0) continue;

        FILE* f = fopen(full_path.c_str(), "rb");
        if (!f) continue;

        size_t fsize = static_cast<size_t>(st.st_size);
        append_tar_header(archive, entry->d_name, fsize, st.st_mtime);

        size_t written = 0;
        size_t n = 0;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
            archive.append(buf, n);
            written += n;
        }
        fclose(f);

        // Pad with zeros up to the next 512-byte block boundary
        size_t pad = (512 - (written % 512)) % 512;
        if (pad > 0) {
            archive.append(pad, '\0');
        }
        file_count++;
    }

    closedir(dir);

    // Terminate the archive with two 512-byte zero blocks
    archive.append(1024, '\0');
    ESP_LOGI(TAG, "Exported %d file(s), archive size: %u bytes", file_count, (unsigned)archive.size());
    return archive;
}

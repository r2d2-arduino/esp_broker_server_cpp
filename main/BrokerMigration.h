#pragma once

class BrokerMigration {
private:
    static bool copy_file(const char* src_path, const char* dst_path);

public:
    // Переносит все файлы из src_dir в dst_dir с заменой и удаляет оригиналы из src_dir
    static int run(const char* src_dir = "/migration", const char* dst_dir = "/db");
};
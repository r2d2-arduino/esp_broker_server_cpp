#pragma once
#include <string>

// File import/export utilities: one-shot migration from the /migration SPIFFS
// partition into /db, and in-memory TAR export of a directory for backup download.
class BrokerMigration {
private:
    static bool copy_file(const char* src_path, const char* dst_path);

public:
    // Move all files from src_dir into dst_dir (overwriting) and delete the originals
    static int run(const char* src_dir = "/migration", const char* dst_dir = "/db");

    // Pack all files of src_dir into a single TAR archive held in memory
    static std::string export_to_tar(const char* src_dir = "/db");
};

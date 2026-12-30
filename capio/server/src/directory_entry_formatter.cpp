/**
 * @file directory_entry_formatter.cpp
 * @brief Implementation of DirectoryEntryFormatter.
 */

#include "storage/directory_entry_formatter.hpp"

#include <algorithm>
#include <cstring>
#include <functional>

#include <dirent.h>

#include "utils/filesystem.hpp"

linux_dirent64 DirectoryEntryFormatter::_fromStat(const std::string &name,
                                                  const struct stat &info) {
    linux_dirent64 record{};
    record.d_ino    = info.st_ino;
    record.d_type   = IFTODT(info.st_mode);
    record.d_reclen = sizeof(linux_dirent64);
    std::strncpy(record.d_name, name.c_str(), sizeof(record.d_name) - 1);
    return record;
}

linux_dirent64 DirectoryEntryFormatter::make(const std::filesystem::path &file_path,
                                             const std::filesystem::path &name,
                                             const unsigned char type) {
    linux_dirent64 record{};
    record.d_ino    = std::hash<std::string>{}(file_path);
    record.d_type   = type;
    record.d_reclen = sizeof(linux_dirent64);
    std::strcpy(record.d_name, name.c_str());
    return record;
}

std::vector<linux_dirent64> DirectoryEntryFormatter::read(const std::filesystem::path &real_path) {
    std::vector<linux_dirent64> records;
    const auto add = [&records](const std::string &name, const std::filesystem::path &entry) {
        struct stat info{};
        static_cast<void>(::lstat(entry.c_str(), &info));
        records.push_back(_fromStat(name, info));
    };
    add(".", real_path);
    add("..", real_path / "..");
    std::error_code error;
    for (std::filesystem::directory_iterator entry(real_path, error), end; !error && entry != end;
         entry.increment(error)) {
        if (const std::string name = entry->path().filename(); !is_forbidden_path(name)) {
            add(name, entry->path());
        }
    }
    return records;
}

std::vector<linux_dirent64>
DirectoryEntryFormatter::slice(const std::vector<linux_dirent64> &entries, const off64_t offset,
                               const off64_t count) {
    constexpr off64_t record = sizeof(linux_dirent64);
    const auto first         = std::min(entries.size(), static_cast<size_t>(offset / record));
    const auto last =
        std::min(entries.size(), first + static_cast<size_t>(std::max<off64_t>(count, 0) / record));
    std::vector<linux_dirent64> records(entries.begin() + first, entries.begin() + last);
    for (size_t i = 0; i < records.size(); ++i) {
        records[i].d_off = static_cast<off64_t>(first + i + 1) * record;
    }
    return records;
}

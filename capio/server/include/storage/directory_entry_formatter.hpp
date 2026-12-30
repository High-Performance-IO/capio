/**
 * @file directory_entry_formatter.hpp
 * @brief Stateless formatter for building and slicing linux_dirent64 directory records.
 */

#ifndef CAPIO_SERVER_STORAGE_DIRECTORY_ENTRY_FORMATTER_HPP
#define CAPIO_SERVER_STORAGE_DIRECTORY_ENTRY_FORMATTER_HPP

#include <filesystem>
#include <string>
#include <vector>

#include <sys/stat.h>

#include "common/dirent.hpp"
#include "common/platform.hpp"

/**
 * @brief Constructs and slices Linux directory-entry records without consulting a file registry.
 *
 * Callers provide names, paths, and file types. This class owns only linux_dirent64 formatting;
 * storage managers remain responsible for lookup and commit decisions.
 */
class DirectoryEntryFormatter {
    /**
     * @brief Construct a record from a name and a stat result.
     * @param name Entry name written to d_name.
     * @param info Stat result supplying the inode and type.
     * @return A zero-initialized record with its metadata filled.
     */
    static linux_dirent64 _fromStat(const std::string &name, const struct stat &info);

  public:
    /**
     * @brief Construct a record for an entry in an in-memory directory.
     * @param file_path Path used for the inode hash.
     * @param name Entry name, including "." or ".." when applicable.
     * @param type Linux file type written to d_type.
     * @return A record ready for CapioFile::addDirectoryEntry to assign d_off.
     */
    static linux_dirent64 make(const std::filesystem::path &file_path,
                               const std::filesystem::path &name, unsigned char type);

    /**
     * @brief Read a real directory as Linux records, including "." and "..".
     * @param real_path Real directory path; no CAPIO path translation is performed here.
     * @return Records in directory order, excluding CAPIO-CL token files.
     * @throws std::bad_alloc If the record vector cannot be allocated.
     */
    static std::vector<linux_dirent64> read(const std::filesystem::path &real_path);

    /**
     * @brief Select a byte range of fixed-size records and assign their d_off values.
     * @param entries All records available to a listing.
     * @param offset First byte of the requested range.
     * @param count Maximum number of bytes to return.
     * @return The selected records, with d_off set to their next-record offsets.
     * @throws std::bad_alloc If the result vector cannot be allocated.
     */
    static std::vector<linux_dirent64> slice(const std::vector<linux_dirent64> &entries,
                                             off64_t offset, off64_t count);
};

#endif // CAPIO_SERVER_STORAGE_DIRECTORY_ENTRY_FORMATTER_HPP

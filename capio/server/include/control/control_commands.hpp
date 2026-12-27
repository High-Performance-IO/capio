#ifndef CAPIO_SERVER_CONTROL_CONTROL_COMMANDS_HPP
#define CAPIO_SERVER_CONTROL_CONTROL_COMMANDS_HPP

#include <filesystem>
#include <string>

#include "control/control_serializer.hpp"

namespace capiocl::engine {
class Engine;
} // namespace capiocl::engine

class FsRoot;
class StorageManager;
class ThreadManager;

/**
 * @brief Serves the mutating control requests COMMIT and RELEASE.
 *
 * Commands receive the managers and engine they mutate explicitly. All other control requests are
 * read-only queries or protocol routing.
 */
class ControlCommands {
    StorageManager &_storage;               ///< files that COMMIT can commit
    ThreadManager &_threads;                ///< waiters that RELEASE can answer
    FsRoot &_root;                          ///< file-system root used to find disk files
    const capiocl::engine::Engine &_engine; ///< CAPIO-CL commit state
    ControlSerializer &_serializer;         ///< JSON reply formatter

    /**
     * @brief Resolve a virtual path without leaving the file-system root
     * @param path virtual path in CAPIO_DIR
     * @return the canonical real path, or nothing if it is not available
     * @throws std::runtime_error If the path is outside the root
     */
    [[nodiscard]] std::optional<std::filesystem::path> _onDisk(const std::string &path) const;

  public:
    /**
     * @brief Create mutating control commands
     * @param storage storage manager used by COMMIT
     * @param threads thread manager used by RELEASE
     * @param root file-system root used by COMMIT
     * @param engine CAPIO-CL engine used by COMMIT
     * @param serializer JSON reply formatter
     */
    ControlCommands(StorageManager &storage, ThreadManager &threads, FsRoot &root,
                    const capiocl::engine::Engine &engine, ControlSerializer &serializer);

    /**
     * @brief Commit a file and wake clients waiting for its commit
     * @param path virtual path of the file
     * @return the JSON reply
     */
    [[nodiscard]] std::string commit(const std::string &path);

    /**
     * @brief Answer the client of a waiter now
     * @param args number of the waiter
     * @return the JSON reply
     */
    [[nodiscard]] std::string release(const std::string &args);
};

#endif // CAPIO_SERVER_CONTROL_CONTROL_COMMANDS_HPP

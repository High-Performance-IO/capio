#ifndef CAPIO_SERVER_CONTROL_COMMANDS_HPP
#define CAPIO_SERVER_CONTROL_COMMANDS_HPP

#include <filesystem>
#include <string>

#include "control/serializer.hpp"

namespace capiocl::engine {
class Engine;
} // namespace capiocl::engine

class FsRoot;
class StorageManager;
class ThreadManager;

/**
 * @brief Serves the mutating control requests COMMIT and RELEASE.
 *
 * COMMIT resolves an in-memory file or a path beneath capio.root, then commits it through the
 * appropriate storage manager or CAPIO-CL engine. RELEASE parses the waiter id and delegates to
 * ThreadManager. These are the only control operations that mutate server state; all other request
 * handling is read-only or protocol routing. Errors are returned as JSON error replies by the
 * dispatcher.
 *
 * The storage manager, thread manager, file-system root, engine, and serializer are borrowed for
 * the command object's lifetime and must outlive it.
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

#endif // CAPIO_SERVER_CONTROL_COMMANDS_HPP

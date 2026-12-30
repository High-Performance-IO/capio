/**
 * @file commands.hpp
 * @brief Mutating control-service command handlers (`COMMIT` and `RELEASE`).
 */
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
 * @brief Serves the mutating control requests `COMMIT` and `RELEASE`.
 *
 * `COMMIT` resolves an in-memory file in StorageManager and commits it via
 * `CapioFile::commitOnTermination()`, or resolves an on-disk path beneath `capio.root` and marks
 * it committed through the CAPIO-CL engine. `RELEASE` parses the waiter identifier and delegates
 * to ThreadManager::release(). These are the only control operations that mutate server state;
 * all other local requests are handled by ControlQueries, and remote targets are routed by
 * ControlDispatcher via ControlRelay. On failure, methods throw `std::runtime_error`, which
 * ControlDispatcher::execute() converts into JSON error replies.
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
     * @brief Commit a file and wake clients waiting for its commit.
     * @param path Virtual path of the file in `CAPIO_DIR`.
     * @return The JSON reply confirming the committed path.
     * @throws std::runtime_error If @p path is neither in memory nor beneath `capio.root`, or
     * escapes `capio.root`.
     */
    [[nodiscard]] std::string commit(const std::string &path);

    /**
     * @brief Answer the client of a releasable waiter immediately.
     * @param args Textual waiter identifier to release.
     * @return The JSON reply confirming the released waiter identifier.
     * @throws std::runtime_error If @p args is not a valid waiter identifier or the waiter cannot
     * be released.
     */
    [[nodiscard]] std::string release(const std::string &args);
};

#endif // CAPIO_SERVER_CONTROL_COMMANDS_HPP

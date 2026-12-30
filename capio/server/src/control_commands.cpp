/**
 * @file control_commands.cpp
 * @brief Implementation of ControlCommands (`COMMIT` and `RELEASE` handlers).
 */
#include "control/commands.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/control.hpp"
#include "common/path.hpp"
#include "storage/manager.hpp"
#include "utils/fs_root.hpp"
#include "utils/thread_manager.hpp"

ControlCommands::ControlCommands(StorageManager &storage, ThreadManager &threads, FsRoot &root,
                                 const capiocl::engine::Engine &engine,
                                 ControlSerializer &serializer)
    : _storage(storage), _threads(threads), _root(root), _engine(engine), _serializer(serializer) {}

std::optional<std::filesystem::path> ControlCommands::_onDisk(const std::string &path) const {
    if (!_root.known()) {
        return std::nullopt;
    }
    std::error_code error;
    const auto root = std::filesystem::canonical(_root.get(), error);
    const auto real = std::filesystem::canonical(_root.real(path), error);
    if (error) {
        return std::nullopt;
    }
    if (std::mismatch(root.begin(), root.end(), real.begin(), real.end()).first != root.end()) {
        throw std::runtime_error(path + " is outside CAPIO_DIR");
    }
    return real;
}

std::string ControlCommands::commit(const std::string &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    if (const auto c_file = _storage.tryGet(path)) {
        c_file->get().commitOnTermination();
    } else if (_onDisk(path)) {
        _engine.setCommitted(path);
    } else {
        throw std::runtime_error("this server does not have " + path);
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: %s committed by a monitor", path.c_str());
    return _serializer.commit(path);
}

std::string ControlCommands::release(const std::string &args) {
    std::uint64_t id = 0;
    if (!(std::istringstream(args) >> id)) {
        throw std::runtime_error("expected the number of a waiter");
    }
    _threads.release(id);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "control: waiter %s released by a monitor",
                     std::to_string(id).c_str());
    return _serializer.release(id);
}

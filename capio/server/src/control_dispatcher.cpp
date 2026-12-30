/**
 * @file control_dispatcher.cpp
 * @brief Implementation of ControlDispatcher envelope parsing and request routing.
 */
#include "control/dispatcher.hpp"

#include <exception>
#include <sstream>
#include <utility>

#include "calf/StlLogger.h"

#include "common/control.hpp"
#include "remote/backend.hpp"

ControlDispatcher::ControlDispatcher(Backend &backend, ClientManager &clients,
                                     StorageManager &storage, HomeNodeService &homes,
                                     ThreadManager &threads,
                                     const RuntimeConfiguration &configuration,
                                     const capiocl::engine::Engine &engine, FsRoot &root,
                                     const std::chrono::milliseconds relay_timeout,
                                     const std::chrono::steady_clock::time_point started)
    : _relay(backend, relay_timeout), _serializer(backend.get_node_name().c_str()),
      _queries(backend, clients, storage, homes, threads, _relay, configuration, engine, root,
               _serializer, started),
      _commands(storage, threads, root, engine, _serializer) {}

std::string ControlDispatcher::execute(const std::string &request, const long payload_bytes) {
    START_LOG(gettid(), "call()");
    std::istringstream words(request);
    std::string code, target, args;
    words >> code >> target >> std::ws;
    std::getline(words, args, '\0');
    try {
        if (!target.empty() && target != CAPIO_CONTROL_TARGET_SELF &&
            target != _serializer.node()) {
            return _relay.ask(target, code + " " + CAPIO_CONTROL_TARGET_SELF + " " + args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_HELLO)) {
            return _serializer.hello();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_INFO)) {
            return _queries.info();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PEERS)) {
            return _queries.peers();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_CLIENTS)) {
            return _queries.clients();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_FILES)) {
            return _queries.files(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_READ)) {
            return _queries.read(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_COMMIT)) {
            return _commands.commit(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_WAITERS)) {
            return _queries.waiters();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_RELEASE)) {
            return _commands.release(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_HISTORY)) {
            return _queries.history();
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PING)) {
            return _queries.ping(args);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_PROBE)) {
            return _queries.probe(args, payload_bytes);
        }
        if (code == std::to_string(CAPIO_CONTROL_REQUEST_CONFIG)) {
            return _queries.config();
        }
        return _serializer.error("invalid request code");
    } catch (const std::exception &failure) {
        return _serializer.error(failure.what());
    }
}

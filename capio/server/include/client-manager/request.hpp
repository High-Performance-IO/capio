/**
 * @file request.hpp
 * @brief Serialized client request dispatch table and server request loop.
 */
#ifndef CAPIO_SERVER_CLIENT_MANAGER_REQUEST_HPP
#define CAPIO_SERVER_CLIENT_MANAGER_REQUEST_HPP

#include <chrono>

#include "utils/types.hpp"

/**
 * @brief Dispatches incoming POSIX client requests serially, one at a time, through a static
 * handler table indexed by `CAPIO_REQUEST_*` code (`common/requests.hpp`).
 *
 * Serialization is enforced by an internal `std::timed_mutex` acquired for the duration of each
 * handler invocation, allowing stop() to wait cleanly for an in-flight request before server
 * teardown destroys shared managers.
 */
class ClientRequestManager {
  public:
    /**
     * @brief Look up the handler registered for client request @p code.
     * @param code `CAPIO_REQUEST_*` request code
     * @return handler function pointer, or `nullptr` if @p code is out of range
     */
    [[nodiscard]] static CSHandler_t handlerOf(int code);

    /**
     * @brief Dispatch client request @p code with argument payload @p request under the request
     * lock.
     * @param code `CAPIO_REQUEST_*` request code
     * @param request NUL-terminated request argument text following the code and space separator
     * @return `true` if @p code was valid and handled; `false` if @p code is not a valid request
     */
    static bool handle(int code, const char *request);

    /**
     * @brief Drain the currently executing request, if any, and permanently block further dispatch.
     *
     * Used during server shutdown before freeing global managers accessed by handlers. Returns
     * `false` immediately without deadlocking if invoked from the handler thread itself (for
     * example during a fatal signal inside a handler).
     *
     * @param timeout maximum duration to wait for an in-flight request to finish
     * @return `true` if no request is executing and further dispatching is locked out; `false` on
     *         timeout or self-call
     */
    static bool stop(std::chrono::milliseconds timeout);

    /**
     * @brief Continuously read and dispatch client requests from `request_buffer` until process
     * exit.
     *
     * Terminates the server via `ERR_EXIT` if an unrecognized request code is received, as that
     * indicates a protocol mismatch between client and server.
     */
    [[noreturn]] static void start();
};

#endif // CAPIO_SERVER_CLIENT_MANAGER_REQUEST_HPP

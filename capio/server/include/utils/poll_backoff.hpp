#ifndef CAPIO_SERVER_UTILS_POLL_BACKOFF_HPP
#define CAPIO_SERVER_UTILS_POLL_BACKOFF_HPP

#include <algorithm>
#include <chrono>
#include <thread>

/**
 * The pause between two checks of a condition that nothing notifies, such as a file on the file
 * system or a CAPIO-CL commit. It starts short, so that a short wait ends soon after its condition
 * holds, and doubles up to MAX_DELAY, so that a long wait costs little.
 */
class PollBackoff {
    std::chrono::milliseconds _delay = MIN_DELAY;

  public:
    static constexpr std::chrono::milliseconds MIN_DELAY{1}, MAX_DELAY{100};

    /// @brief How long the next call to wait() sleeps
    [[nodiscard]] std::chrono::milliseconds delay() const { return _delay; }

    void wait() {
        std::this_thread::sleep_for(_delay);
        _delay = std::min(_delay * 2, MAX_DELAY);
    }
};

#endif // CAPIO_SERVER_UTILS_POLL_BACKOFF_HPP

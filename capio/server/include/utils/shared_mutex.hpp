/**
 * @file shared_mutex.hpp
 * @brief Lightweight RAII shared-lock guard for `SharedMutex`-compatible mutexes.
 */
#ifndef CAPIO_SHARED_MUTEX_HPP
#define CAPIO_SHARED_MUTEX_HPP

#include <shared_mutex>

/**
 * @brief Non-copyable RAII guard that acquires a shared (reader) lock for the current scope.
 *
 * Mirrors `std::lock_guard` for shared ownership by calling `lock_shared()` on construction and
 * `unlock_shared()` on destruction without the extra ownership-flag overhead of `std::shared_lock`.
 *
 * @tparam SharedMutex Mutex type providing `lock_shared()` and `unlock_shared()`.
 */
template <typename SharedMutex> class shared_lock_guard {
  public:
    /**
     * @brief Acquire shared ownership of @p m.
     * @param m Shared mutex to lock for the guard's lifetime.
     */
    explicit shared_lock_guard(SharedMutex &m) : mutex_(m) { mutex_.lock_shared(); }

    /// @brief Release shared ownership of the guarded mutex.
    ~shared_lock_guard() { mutex_.unlock_shared(); }

    shared_lock_guard(const shared_lock_guard &)            = delete;
    shared_lock_guard &operator=(const shared_lock_guard &) = delete;

  private:
    SharedMutex &mutex_; ///< Borrowed shared mutex held until destruction.
};

#endif // CAPIO_SHARED_MUTEX_HPP

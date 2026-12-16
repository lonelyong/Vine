#pragma once

#include <vine/async/async_global.hpp>

#include <utility>

VN_ASYNC_NS_BEGIN

namespace detail
{

/**
 * @brief Shared implementation of the RAII guards returned by the async lock primitives.
 *
 * @details
 * - `Lock` is the lock type; `Unlock` is the member function called while the guard holds it.
 * - Every guard exposes the same surface: `unlock()`, `owns_lock()`, `mutex()` and `operator bool`,
 *   matching the standard lock guards (`std::unique_lock` / `std::shared_lock`) and folly's `LockBase`.
 *   `owns_lock()` mirrors `std::unique_lock::owns_lock` (design D6).
 * - A guard adopts an already-held lock through its explicit pointer constructor; the constructor does not
 *   acquire the lock itself.
 *
 * @tparam Lock Lock type guarded.
 * @tparam Unlock Lock member function that releases the lock.
 */
template <typename Lock, void (Lock::*Unlock)()>
class BasicLockGuard
{
  public:
    BasicLockGuard() noexcept = default;

    BasicLockGuard(const BasicLockGuard&)            = delete;
    BasicLockGuard& operator=(const BasicLockGuard&) = delete;

    /**
     * @brief Transfers ownership of the held lock from another guard.
     *
     * @param other Guard to move from; it becomes empty.
     */
    BasicLockGuard(BasicLockGuard&& other) noexcept
      : lock_(std::exchange(other.lock_, nullptr))
    {}

    /**
     * @brief Moves another guard into this one, releasing any lock this guard held first.
     *
     * @param other Guard to move from; it becomes empty.
     * @return This guard.
     */
    BasicLockGuard& operator=(BasicLockGuard&& other) noexcept
    {
        if (this != &other) {
            unlock();
            lock_ = std::exchange(other.lock_, nullptr);
        }
        return *this;
    }

    ~BasicLockGuard()
    {
        unlock();
    }

    /**
     * @brief Adopts a lock the caller already holds.
     *
     * @param lock Lock to release on destruction or unlock(); must already be held by the caller.
     */
    explicit BasicLockGuard(Lock* lock) noexcept
      : lock_(lock)
    {}

    /**
     * @brief Releases the held lock early; the guard becomes empty.
     */
    void unlock() noexcept
    {
        if (auto* lock = std::exchange(lock_, nullptr)) {
            (lock->*Unlock)();
        }
    }

    /**
     * @brief Returns whether this guard currently owns a lock.
     *
     * @return true while the guard holds a lock.
     */
    [[nodiscard]]
    bool owns_lock() const noexcept
    {
        return lock_ != nullptr;
    }

    /**
     * @brief Returns whether this guard currently owns a lock.
     *
     * @return true while the guard holds a lock.
     */
    [[nodiscard]]
    explicit operator bool() const noexcept
    {
        return owns_lock();
    }

    /**
     * @brief Returns the lock this guard releases, or null when the guard is empty.
     *
     * @return The guarded lock, or null.
     */
    [[nodiscard]]
    Lock* mutex() const noexcept
    {
        return lock_;
    }

  private:
    /// Lock held by this guard; null when empty.
    Lock* lock_{ nullptr };
};

} // namespace detail

VN_ASYNC_NS_END

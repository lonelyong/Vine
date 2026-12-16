#pragma once

#include "async_global.hpp"

#include <type_traits>
#include <utility>

VN_ASYNC_NS_BEGIN

/**
 * @brief RAII guard that runs a callback when it goes out of scope.
 *
 * Lives in a coroutine frame, so the callback runs across co_await boundaries
 * — on normal completion, on exception unwinding, and when the frame is
 * destroyed mid-suspension. The callback must not throw (destructors are
 * noexcept). Use dismiss() to skip it.
 *
 * The guard is as movable as the callback is: the constructor and the move constructor are
 * `noexcept` exactly when `F`'s move is, because claiming otherwise would turn a throwing move
 * into std::terminate rather than into the caller's exception.
 *
 * @tparam F Callback type invoked on destruction.
 */
template <typename F>
class Finally {
  public:
    explicit Finally(F f) noexcept(std::is_nothrow_move_constructible_v<F>)
      : f_(std::move(f))
    {}

    Finally(Finally&& other) noexcept(std::is_nothrow_move_constructible_v<F>)
      : active_(std::exchange(other.active_, false))
      , f_(std::move(other.f_))
    {}

    Finally(const Finally&)            = delete;
    Finally& operator=(const Finally&) = delete;
    Finally& operator=(Finally&&)      = delete;

    ~Finally()
    {
        if (active_) {
            f_();
        }
    }

    /**
     * @brief Prevents the callback from running.
     */
    void dismiss() noexcept
    {
        active_ = false;
    }

  private:
    /// Declared before f_: the move constructor dismisses the source before moving the callback,
    /// so a throwing callback move leaves the source inactive instead of calling a partially
    /// moved-from callback from its destructor.
    bool active_{ true };
    F    f_;
};

/**
 * @brief Creates a Finally guard running f when it goes out of scope.
 *
 * The guard is [[nodiscard]]: it does its work in its destructor, so writing `makeFinally(f);` as
 * a statement would run f at the end of that statement - the one moment a cleanup guard is not
 * meant to fire.
 *
 * @tparam F Callback type.
 * @param f Callback invoked on destruction; must not throw.
 * @return A move-only guard.
 */
template <typename F>
[[nodiscard]]
Finally<std::decay_t<F>> makeFinally(F&& f)
{
    return Finally<std::decay_t<F>>{ std::forward<F>(f) };
}

VN_ASYNC_NS_END

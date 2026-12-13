#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <coroutine>

#include <QObject>

VN_APPFW_NS_BEGIN
namespace async
{

/**
 * @brief Scheduler that resumes coroutines on the thread of this QObject.
 *
 * @details
 * - Construct it on the thread whose event loop should drive the coroutines; `co_await scheduler.schedule()` moves the
 *   continuation there, wherever the awaiting coroutine was resumed from.
 * - The scheduler must outlive every coroutine scheduled on it, and the owning thread must run an event loop.
 * - TEST-OWNED: this is the Qt coroutine glue the async tests need, not framework vocabulary; the framework's own
 *   production seam is MainThreadDispatcher::resumeOnMainThread(). It lives here so the shipped library carries no
 *   extension point without a production consumer (`G8`).
 */
class Scheduler final : public QObject {
  public:
    /**
     * @brief The awaiter `schedule()` hands a coroutine: it always suspends, then resumes through this scheduler.
     */
    class ScheduleAwaiter {
      public:
        /**
         * @brief Creates the awaiter for one scheduler.
         *
         * @param scheduler Scheduler that resumes the coroutine; it must outlive the suspension.
         */
        explicit ScheduleAwaiter(Scheduler* scheduler) noexcept
          : scheduler_(scheduler)
        {}

        /**
         * @brief Always false: scheduling is a suspension point, never an inline resume.
         *
         * @return false.
         */
        [[nodiscard]]
        bool await_ready() const noexcept
        {
            return false;
        }

        /**
         * @brief Hands the awaiting coroutine to the scheduler's thread.
         *
         * @param h Coroutine to resume there.
         */
        void await_suspend(std::coroutine_handle<> h) noexcept
        {
            scheduler_->postResume(h);
        }

        /// Nothing to produce: the awaited result is the switch of thread itself.
        void await_resume() const noexcept
        {}

      private:
        Scheduler* scheduler_;
    };

  public:
    /**
     * @brief Creates the scheduler on the calling thread.
     *
     * @param parent Qt parent, or nullptr for none.
     */
    explicit Scheduler(QObject* parent = nullptr);

    /**
     * @brief Destroys the scheduler; no coroutine may still await it.
     */
    ~Scheduler() override;

  public:
    /**
     * @brief Returns an awaiter that resumes the coroutine on this scheduler's thread.
     *
     * @return The awaiter; it borrows this scheduler.
     */
    [[nodiscard]]
    ScheduleAwaiter schedule() noexcept
    {
        return ScheduleAwaiter{ this };
    }

  private:
    /**
     * @brief Queues one resume on this object's thread.
     *
     * @param h Coroutine to resume once the thread's event loop turns.
     */
    void postResume(std::coroutine_handle<> h);
};

} // namespace async
VN_APPFW_NS_END

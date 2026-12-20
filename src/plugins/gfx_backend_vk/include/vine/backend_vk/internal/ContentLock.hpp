#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE CONTENT CACHES' ONE LOCK (`G10`): the tables are edited at a frame head or by a host verb, never on the
 *        recording path, and this object is the proof a table verb holds it (`G4`).
 *
 * @details
 * - WHY ONE LOCK FOR ALL THREE CACHES. A frame head resolves a draw's program, geometry, pipeline and textures under
 *   one hold, and a host release may touch any table at any time: a lock per table would either make one resolution
 *   take several locks at once (and define an order between them) or leave a release that touches two tables only
 *   half-protected. One lock, one acquisition per frame head, and the proof type (`Lock`) is what the sub-cache verbs
 *   ask for instead of a comment.
 * - WHY THE COUNTERS ARE ATOMIC. Reading them does not take the lock: a test asks `acquisitions()` while no frame is
 *   in flight, and the number must not change the mechanism it measures. `waits` is counted the way the frame gate
 *   counts its own (try the lock, count a failure, then block), so "a steady frame never waited" is measured
 *   identically at both places.
 * - WHY THE GUARD IS NOT DEFAULT-CONSTRUCTIBLE. Only @ref lock may hand one out, so a verb whose parameter is
 *   `const Lock&` cannot be called by code that did not take this lock (see the class note on `ContentCaches`).
 *
 * @warning Not recursive: holding one and calling a verb that takes its own lock (for example a release) deadlocks.
 *          A verb that needs the lock takes it; a verb that is handed the proof does not.
 */
class ContentLock final {
  public:
    /**
     * @brief THE PROOF THAT A TABLE VERB RUNS UNDER THE LOCK: a move-only guard that releases the lock when it goes.
     *
     * @details
     * - A parameter `const Lock&` is how "I hold the content lock" is stated once at the call site instead of at every
     *   verb it reaches (`G4`). The content caches' table verbs take it; fixed facts set at `create` (the entry
     *   points, the layouts, the device limits) do not, because they never change while the device is up.
     * - A FRAME HOLDS IT ONCE, at its head: `ContentPlanner::planCommand` / `planFullscreen` / `resolveTextures` run
     *   there, and everything the recording path needs afterwards is a value (see `FrameHead`).
     * - HOST VERBS (release, progress, `endFrame`) take it internally: they are announcements, not frame work.
     */
    class Lock final {
      public:
        /** @brief Takes over @p other's hold. */
        Lock(Lock&& other) noexcept = default;

        /** @brief Releases any hold this object had, then takes over @p other's. */
        Lock& operator=(Lock&& other) noexcept = default;

        Lock(const Lock&)            = delete;
        Lock& operator=(const Lock&) = delete;

        /** @brief Answers whether this object is holding the lock. */
        explicit operator bool() const noexcept
        {
            return held_.owns_lock();
        }

      private:
        friend class ContentLock;

        /** @brief Builds an unheld guard: only @ref ContentLock::lock may hand one out. */
        Lock() noexcept = default;

        explicit Lock(std::unique_lock<std::mutex> held) noexcept
          : held_(std::move(held))
        {}

        std::unique_lock<std::mutex> held_{};
    };

  public:
    ContentLock() = default;

    ContentLock(const ContentLock&)            = delete;
    ContentLock& operator=(const ContentLock&) = delete;

  public:
    /**
     * @brief Takes the lock, counting the acquisition (and the wait when another holder was in the way).
     *
     * @details
     * - THE ACQUISITION IS COUNTED BEFORE BLOCKING, so the number says "a caller asked for the caches", not "a caller
     *   got in": a test that asserts the count does not grow with draw packets must not depend on how long a
     *   concurrent holder took. A caller that had to WAIT is counted too: the try says whether the lock was free, and
     *   the count is the witness that a steady frame never waits for another frame's head.
     *
     * @return The hold; it releases the lock when it goes out of scope.
     */
    [[nodiscard]] Lock lock() const
    {
        acquisitions_.fetch_add(1U, std::memory_order_relaxed);
        std::unique_lock<std::mutex> held(mutex_, std::defer_lock);
        if (!held.try_lock()) {
            waits_.fetch_add(1U, std::memory_order_relaxed);
            held.lock();
        }
        return Lock(std::move(held));
    }

    /**
     * @brief Gets how many times @ref lock was called over this device's lifetime.
     *
     * @return The acquisitions, cumulative (atomic; reading it takes no lock).
     */
    std::uint64_t acquisitions() const noexcept
    {
        return acquisitions_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Gets how many of those acquisitions had to WAIT for another holder.
     *
     * @details
     * - THE HALF A CONTENTION CLAIM NEEDS: `acquisitions()` says how often the lock was asked for and this says how
     *   often the asker blocked - a steady single-engine loop is where zero is expected, and a number that grows
     *   there is what a regression would show.
     *
     * @return The waits, cumulative (atomic; reading it takes no lock).
     */
    std::uint64_t waits() const noexcept
    {
        return waits_.load(std::memory_order_relaxed);
    }

  private:
    mutable std::mutex                 mutex_{};
    mutable std::atomic<std::uint64_t> acquisitions_{ 0 };
    mutable std::atomic<std::uint64_t> waits_{ 0 };
};

VN_BACKEND_VK_NS_END

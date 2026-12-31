#pragma once

#include <cstddef>
#include <utility>

#include <meshstudio/kit/Operation.hpp>
#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

/**
 * @brief The progress and cancellation primitives the kit's in-place operations share.
 *
 * @details
 * - This header is the kit's implementation, not its vocabulary: it is not installed, it carries no stability
 *   promise, and no public header includes it. It owns the one batched progress meter, the one cancellation
 *   diagnostic and the one cancelled result shape; geometry helpers live in `OperationDetail.hpp`.
 */
namespace meshstudio::kit::detail
{

/// The one cancellation diagnostic every in-place operation reports (see ADR-2026-12-05 D14).
inline constexpr const char8_t kCancelledMessage[] = u8"the operation was cancelled";

/// Work units between progress reports inside a tight loop; keeps reporting overhead off the per-item path.
constexpr std::size_t kProgressBatch = 16384u;

/**
 * @brief One operation's progress scale plus batched reporting and cancellation polling.
 *
 * @details
 * - A tick is one counter addition plus a cancellation poll; the scope is advanced only once per batch, so a
 *   million-triangle loop does not construct a progress report per element while the bar still moves and a stop
 *   request is observed at the next element.
 * - `total_work` is the estimated unit count; a caller that over- or under-estimates still gets monotonic progress
 *   because ProgressScope clamps the scale.
 */
class WorkMeter {
  public:
    WorkMeter(vn::progress::ProgressRange progress, const std::size_t total_work)
      : scope_(std::move(progress), {}, total_work > 0u ? static_cast<double>(total_work) : 1.0)
      , active_(scope_.isActive())
    {}

    bool isCancelled() const
    {
        return active_ && scope_.isCancelled();
    }

    /**
     * @brief Accounts for @p units of work and returns false once a stop was requested.
     *
     * @param units Work units completed; defaults to one loop element.
     */
    bool tick(const std::size_t units = 1u)
    {
        if (!active_) {
            return true;
        }
        pending_ += units;
        if (pending_ >= kProgressBatch) {
            scope_.next(static_cast<double>(pending_));
            pending_ = 0u;
        }
        return !scope_.isCancelled();
    }

    /// Reports the remaining units and returns false when the final report requested a stop.
    bool finish()
    {
        if (!active_) {
            return true;
        }
        if (pending_ > 0u) {
            scope_.next(static_cast<double>(pending_));
            pending_ = 0u;
        }
        return !scope_.isCancelled();
    }

  private:
    vn::progress::ProgressScope scope_;
    bool                       active_{ false };
    std::size_t                pending_{ 0u };
};

/// @return The shared `OperationResult` for a cancelled in-place run: ok, unchanged, one diagnostic.
inline OperationResult cancelledResult()
{
    OperationResult result;
    result.ok      = true;
    result.changed = false;
    result.message = vn::String(kCancelledMessage);
    return result;
}

} // namespace meshstudio::kit::detail

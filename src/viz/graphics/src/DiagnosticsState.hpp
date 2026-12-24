#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

#include <vine/String.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/graphics_global.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief The shared mutable state behind one diagnostic route (`Diagnostics`): counters and the host's sink.
 *
 * @details
 * - WHY IT IS SEPARATE FROM `Diagnostics` (`G1` / `G10`): a device borrows every engine route installed on it, and
 *   reports may be in flight on one engine's frame thread while another engine installs or removes its route. The
 *   route therefore holds its state by shared ownership: a device report snapshots the state handles it will call
 *   under its own lock and invokes them after releasing it, so removing a route (or destroying the engine that
 *   owned it) cannot invalidate a report already on its way through. `Diagnostics` stays the public value the host
 *   and the engine name; this is the mechanism both sides share.
 * - THREADING: counters are relaxed atomics; the sink is copied out under `sink_mutex_` and invoked with none held,
 *   so a sink may report again or run on two threads at once. The replaced sink is destroyed outside the lock.
 */
struct DiagnosticsState {
    void                          setSink(vn::graphics::DiagnosticSink sink);
    vn::graphics::DiagnosticSink  sink() const;
    void                          report(const vn::graphics::RenderDiagnostic& diagnostic);
    void                          report(vn::graphics::DiagnosticSeverity severity,
                                        vn::graphics::DiagnosticCategory category,
                                        const vn::String&                message);
    bool                          reportOnce(ReportOnce& episode, const vn::graphics::RenderDiagnostic& diagnostic);
    bool                          reportOnce(ReportOnce&                      episode,
                                             vn::graphics::DiagnosticSeverity severity,
                                             vn::graphics::DiagnosticCategory category,
                                             const vn::String&                message);
    std::uint64_t                 total() const noexcept;
    std::uint64_t                 total(vn::graphics::DiagnosticOrigin origin) const noexcept;
    std::uint64_t                 count(vn::graphics::DiagnosticCategory category) const noexcept;
    bool                          clean() const noexcept;

    /// One counter per (origin, category); `DiagnosticOrigin::Count` sizes the first dimension, the SDK's `Count` the
    /// second. ATOMIC because a backend reports from the engine thread while the host reports its own findings.
    std::array<std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(vn::graphics::DiagnosticCategory::Count)>,
               static_cast<std::size_t>(vn::graphics::DiagnosticOrigin::Count)>
        per_category_{};
    /// One counter per origin; `DiagnosticOrigin::Count` is its size.
    std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(vn::graphics::DiagnosticOrigin::Count)> per_origin_{};
    /// Guards `sink_` only: a report copies the sink out under it and calls it after releasing.
    mutable std::mutex           sink_mutex_;
    vn::graphics::DiagnosticSink sink_;
};

} // namespace detail

VN_GRAPHICS_NS_END

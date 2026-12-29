#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/DeviceReports.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/FrameRecording.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE REUSABLE PER-FRAME VALUES one driver opens for a frame transaction and clears on its every exit.
 *
 * @details
 * - WHY A VALUE AND NOT LOOSE DRIVER FIELDS (`G1` / `G3` / `G14`): the frame head, recording state, target claims, residency
 *   admissions and barrier tally all describe ONE frame in progress, not the durable driver. Grouping them makes the
 *   boundary explicit: a transaction opens them, the transaction phases read and write them, and the transaction
 *   releases them in reverse.
 * - STORAGE STAYS ON THE DRIVER (`G10`): this value is a member of `FrameDriver`; the vectors and tables it owns keep
 *   their capacity across frames, so a steady frame reuses them instead of allocating.
 * - THE LIVE LIFETIME IS THE TRANSACTION (`FrameRun`): the workspace is only valid while its frame run is open. The
 *   driver clears the frame-local records on every exit before the next transaction may begin.
 * - `content_before` / `submitted` are the transaction's book staging: the snapshot taken when the frame began and the
 *   submission verdict the destructor publishes. A warm-up uses the same workspace but leaves the published frame
 *   books alone.
 */
struct FrameWorkspace {
    FrameHead          head{};           ///< One slot per runnable pass, reused across frames.
    FrameRecording     recording{};      ///< What this frame claimed, moved, lent and must undo.
    TargetTable::Claims claims{};        ///< This frame's target claims; released on every transaction exit.
    FrameAdmissions    admissions{};     ///< This frame's residency admissions and shares.
    BarrierTally       tally{};          ///< Cumulative recording diagnostics on the driver.
    ContentTotals      content_before{}; ///< Content totals when the transaction opened (for its book delta).
    bool               submitted{ false }; ///< Whether the transaction's queue submission was accepted.
};

VN_BACKEND_VK_NS_END

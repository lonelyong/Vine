#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

#include <vine/backend_vk/internal/ImageLayout.hpp>
#include <vine/backend_vk/internal/WindowTarget.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

struct TargetObjects;

/**
 * @brief ONE layout record a frame moved on ANOTHER target, and the value it had before (see `rewindUnrunFrame`).
 *
 * @details
 * - WHY IT IS NOT "RESET TO UNDEFINED": a sampled source or a shadow map may hold a picture an EARLIER frame wrote and
 *   nothing in this frame would reproduce - so a frame the GPU never ran has to put back exactly what the record said,
 *   not the "nothing was ever drawn here" value this frame's own attachment sets get.
 * - The DEPTH picture is a flag rather than a record pointer because a borrowed or resolved depth record is reached
 *   through `TargetObjects`' accessors, not by address (see `setDepthPictureLayout`).
 */
struct MovedLayout {
    TargetObjects* images{ nullptr };                  ///< The target whose record moved.
    std::size_t    color_index{ 0U };                  ///< The colour picture that moved (when `depth_picture` is false).
    bool           depth_picture{ false };             ///< True when the DEPTH picture moved.
    ImageLayout    previous{ ImageLayout::Undefined }; ///< What the record stated before the move.
};

/**
 * @brief ONE FRAME'S OWN STATE, kept by its driver: what it claimed, which records it moved, and what it must undo.
 *
 * @details
 * - WHY THE DRIVER OWNS IT (`G1` / `G6`). Every member is a fact about ONE frame's recording, and the phases of the
 *   frame body are steps that read and write the same value - so it is one value they share rather than a dozen locals
 *   threaded between them (`G3`: the flow reads in one pass because its state is named in one place).
 * - WHAT DOES NOT BELONG HERE: the passes and their resolved plans (see FrameHead), the constants ring and the
 *   descriptor pool (see FrameScratch), the report (see FrameBooks). This is only what the frame body itself decides
 *   and must be able to UNDO when its commands never reached the queue (see `rewindUnrunFrame`).
 * - THE READ SET IS NOT HERE EITHER (`G1`): each `FrameHead::Pass` keeps the record its full-screen packets sample and
 *   the one its shadow map comes from, resolved at the claim (see `resolveReadSet`). A second list beside those slots
 *   would be the same fact in two places, and the release window (R6: a host may release at any moment) is closed by
 *   the slot that already shares ownership of what it draws into.
 * - `clear()` KEEPS THE CAPACITY, so a steady frame stops allocating these - the promise this storage exists for.
 */
struct FrameRecording {
    /// The presenter this frame draws into (resolved from `present_to`), or null.
    WindowTarget* window{ nullptr };
    /// Whether the window's image is STILL HELD, and therefore must be given back on every path that does not present.
    bool window_acquired{ false };
    /// Whether this frame's window pass found no image (`acquire` failed once): a later window pass in the same frame
    /// neither asks again (the rebuild it would start is the one that just failed) nor draws.
    bool window_refused{ false };
    /// Whether this frame OWES the surface a picture: set with the acquire (which is the promise a present keeps), and
    /// NOT cleared by the give-back - see `giveBackWindowImage` and `unrunOutcome`.
    bool picture_owed{ false };
    /// Whether the requested window lost its surface during this frame's acquire; the frame answers
    /// `PresentOutcome::Lost` even when no image was acquired.
    bool window_lost{ false };
    /// A pass lost its target claim this frame (see TargetTable::Claims): the conflict episode stays open.
    bool claim_refused{ false };
    /// A pass was left out for a reason that has already been reported (the "nothing I can run" sentence would repeat it).
    bool refused_pass{ false };
    /// Whether a pass has already drawn into the acquired image (the first one may clear what it finds there).
    bool window_written{ false };
    /// The off-screen attachment sets an earlier pass of THIS frame has written, identified by the record `PassTarget`
    /// keeps alive. A multisampled set's sample buffers are discarded by the frame's last writer, so its first pass of
    /// a new frame has no samples to load; only a set already written in this frame may preserve them (see
    /// `FrameDriver::recordPass`). Small per frame, so a linear scan avoids an allocation on the recording path.
    std::vector<const TargetObjects*> written_targets{};
    /// Whether a draw this frame named could not be recorded (the refused-content episode stays open).
    bool content_refused{ false };
    /// Whether a draw this frame announced more typed lights than the block carries (the light-overflow episode stays
    /// open - see `FrameDriver::lights_report_`). It is NOT a content refusal: the draw is recorded without them.
    bool lights_dropped{ false };
    /// What the frame states it ran (see FrameCounters): counted from the frame's SHAPE, not from the commands.
    vn::graphics::FrameCounters counters{};
    /// The depths THIS frame lends (`RenderTarget::shareDepth`), so the map a pass samples skips them. A frame lends a
    /// handful at most, so this is a small vector scanned linearly - an `unordered_set` would allocate a node per entry
    /// on the recording path, which is exactly what this value exists to stop.
    std::vector<const vn::graphics::RenderTarget*> lent_depths{};
    /// The layout records this frame moved on ANOTHER target, with the value each stated before (see MovedLayout).
    std::vector<MovedLayout> moved_layouts{};
    /// The timestamp sample buffer (see FrameTiming): resized per sampled frame, never rebuilt.
    std::vector<std::uint64_t> stamp_values{};
    /// Whether this frame's GPU time is sampled at all (see ensureTimestampQueries).
    bool per_pass_clock{ false };
    /// The timestamp queries for this frame: the frame's pair plus one boundary per pass.
    std::uint32_t query_count{ 0 };
    /// Whether the frame's debug-utils region is open (and must be closed before the command buffer ends).
    bool frame_labelled{ false };

    /**
     * @brief Drops the frame-local records (the layout log and the written-target ledger) once the frame is over.
     *
     * @details
     * - The layout log exists so a frame that never reached the queue can put every record back
     *   (`rewindUnrunFrame`), and the written-target ledger names the off-screen records this frame drew into; both
     *   are stale once the frame is over. The records they NAME are held by the pass slots, not by these lists, so
     *   the hold ends with `FrameHead::clear`.
     */
    void clearFrameRecords() noexcept
    {
        moved_layouts.clear();
        written_targets.clear();
    }

    /**
     * @brief Gives the presentation engine's image back without presenting it (see WindowTarget::abandonFrame).
     *
     * @details
     * - THE ACQUIRE IS A PAIR OR IT IS A LEAK: `vkAcquireNextImageKHR` took an image and signalled its semaphore, and
     *   only a present hands it back - so every path that will not present calls this ONE act.
     * - IT CLEARS THE HOLD, NOT THE PROMISE: `window_acquired` answers "the image is still owed back", `picture_owed`
     *   answers "this frame promised the surface a picture". The frame's answer is `unrunOutcome`, which reads the
     *   SECOND - so a give-back that erased both would make the one answer a host must act on unreachable on exactly
     *   the paths it exists for.
     */
    void giveBackWindowImage() noexcept
    {
        if (window_acquired && window != nullptr) {
            window->abandonFrame();
            window_acquired = false;
        }
    }

    /**
     * @brief Answers a frame that will not present: `Lost` when it owed the surface a picture, `Skipped` when it never
     *        had one to deliver.
     *
     * @details
     * - ONE DECISION, EVERY EXIT THAT DOES NOT PRESENT (see `FrameDriver::executeFrame`): the buffer that will
     *   not begin, the buffer that will not end, and the submission the fence never confirmed. Each calls this, so
     *   "what does a frame that did not run answer" is stated once instead of being re-derived per failure path.
     * - `Skipped` is `PresentOutcome`'s "there was nothing to present": a frame with no window at all (an off-screen
     *   target), and one whose walk claimed no pass before it ever reached the queue (the walk withdraws the promise
     *   itself - a rebuild cannot fix a content refusal, so it must not be asked for).
     *
     * @return #PresentOutcome::Lost or #PresentOutcome::Skipped, per the frame's own promise.
     */
    vn::graphics::PresentOutcome unrunOutcome() const noexcept
    {
        return (picture_owed || window_lost) ? vn::graphics::PresentOutcome::Lost : vn::graphics::PresentOutcome::Skipped;
    }

    /** @brief Answers whether an earlier pass of THIS frame wrote the off-screen @p target. */
    bool targetWritten(const TargetObjects* target) const noexcept
    {
        for (const TargetObjects* written : written_targets) {
            if (written == target) {
                return true;
            }
        }
        return false;
    }

    /** @brief Records that a pass of this frame wrote the off-screen @p target. */
    void noteTargetWritten(const TargetObjects* target)
    {
        if (target != nullptr && !targetWritten(target)) {
            written_targets.push_back(target);
        }
    }

    /** @brief Forgets the last frame's entries and keeps their capacity. */
    void clear() noexcept
    {
        window          = nullptr;
        window_acquired = false;
        window_refused  = false;
        picture_owed    = false;
        window_lost     = false;
        claim_refused   = false;
        refused_pass    = false;
        window_written  = false;
        written_targets.clear();
        content_refused = false;
        lights_dropped  = false;
        per_pass_clock  = false;
        query_count     = 0U;
        frame_labelled  = false;
        counters        = {};
        lent_depths.clear();
        moved_layouts.clear();
        stamp_values.clear();
    }
};

VN_BACKEND_VK_NS_END

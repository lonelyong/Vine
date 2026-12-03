#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/String.hpp>

#include "Residency.hpp"
#include "graphics_global.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief Counters about one frame's RECORDING: the pass scopes, the packets, the draws, the skipped components.
 *
 * @details
 * - This is the SDK's vocabulary for "what shape was this frame", so a host, a HUD and a gate can ask the same
 *   question of any backend (see RenderEngine::frameReport) and read the SAME numbers the backend's own evidence
 *   uses, instead of counting a second time from outside.
 * - Per frame: an answer describes the frame that just ended, never a running total (RetentionStats is where the
 *   numbers that only grow live).
 * - A backend that keeps no counters answers "no counters" rather than zeros - an empty frame and an unmeasured one
 *   are different answers.
 */
struct VN_GRAPHICS_API FrameCounters {
    std::uint64_t passes{ 0 };            // Pass scopes recorded.
    std::uint64_t draw_packets{ 0 };      // Draw packets recorded - one per pass and view (see DrawPacket).
    std::uint64_t draws{ 0 };             // Draws those packets submitted (one per DrawItem; a full-screen packet submits one).
    std::uint64_t invalid_schedules{ 0 }; // Cyclic pass-dependency components skipped (reported by the engine).
};

/**
 * @brief Counters about what is retained, and what it cost to let go.
 *
 * @details
 * - Cumulative for the backend's lifetime, unlike FrameCounters: these are the numbers behind "the frame path never
 *   idles the device" and "the retained set does not grow with the frame count".
 */
struct VN_GRAPHICS_API RetentionStats {
    std::uint64_t released_nodes{ 0 }; // Objects released so far.
    std::uint64_t device_waits{ 0 };   // Counted device idles (destructive paths only).
    /// What is resident NOW, per kind (see @ref ResidencyLedger); disengaged when the backend keeps no such account.
    std::optional<ResidencyLedger> residency;
};

/**
 * @brief Where the frame clock is: submitted versus provably complete.
 *
 * @details
 * - SUBMITTED IS NOT COMPLETED, and a host that wants to know whether the GPU is keeping up needs both: `submitted`
 *   counts frames handed to the queue, `completed` counts frames whose GPU work is provably done, and the difference
 *   is how many frames are still in flight.
 * - A backend's proof of completion is its own (this one reads the command slot being recycled - see
 *   `FrameTimeline.hpp`); the SDK's vocabulary is only the two watermarks, so a host, a HUD or a gate asks any
 *   backend the same question.
 * - Cumulative for the backend's lifetime, like RetentionStats. There is no frame-scoped half here, because a
 *   watermark that could go backwards would be a lie.
 */
struct VN_GRAPHICS_API FrameProgress {
    std::uint64_t submitted{ 0 }; // Frames handed to the queue so far.
    std::uint64_t completed{ 0 }; // Frames whose GPU work is provably done (monotonic).
    /// Frames handed to the platform's PRESENT path so far (monotonic).
    ///
    /// PRECISELY WHAT IT PROVES: the executor reached the present call for this frame and the platform accepted it
    /// (a successful present, not a lost swapchain). It is NOT "the picture is on the glass" - that needs a
    /// present-timing extension this backend does not require - and it is not the same clock as @ref completed:
    /// a frame can be GPU-complete and still queued for presentation. A host reading the WINDOW itself (a
    /// screenshot, a pixel probe) waits for THIS number to reach the frame it wants, then reads.
    std::uint64_t presented{ 0 };

    /**
     * @brief Gets how many frames are submitted and not yet provably complete.
     *
     * @return Frames in flight, never negative (a backend may report completion first).
     */
    [[nodiscard]] std::uint64_t inFlight() const noexcept
    {
        return submitted > completed ? submitted - completed : 0;
    }
};

/**
 * @brief What one frame ADDED to and DROPPED from GPU residency (a per-frame DELTA).
 *
 * @details
 * - THE FRAME'S OWN NUMBERS, not running totals: "this frame uploaded 3 streams / 128 KiB and released one texture"
 *   is the question a HUD, a gate or a profile asks. The layers keep cumulative counters (see StreamUploads /
 *   MaterialImages), so the backend takes the difference across one frame and answers it here.
 * - COUNTS AND BYTES ARE SEPARATE on purpose: one 64 MiB model is ONE stream upload whose byte count is the thing
 *   that matters, while a thousand tiny edits are many uploads of little weight.
 * - What counts as an upload: a stream bind built (each copies its bytes once) and a texture image built (a new
 *   revision of one texture is a new upload). An ALIASED stream - one that shares another drawable's bind - copies
 *   nothing and is not counted here; the layer's `aliases()` answers that separately.
 * - A release is an entry the layer let go of because no live content declared it (never an explicit host release,
 *   which is already an announcement).
 */
struct VN_GRAPHICS_API FrameUploads {
    std::uint64_t stream_uploads{ 0 };   ///< Stream binds built this frame (each one copies its bytes once).
    std::uint64_t stream_bytes{ 0 };     ///< Bytes those binds copied.
    std::uint64_t stream_releases{ 0 };  ///< Stream entries that left the residency this frame.
    std::uint64_t texture_uploads{ 0 };  ///< Texture images built this frame.
    std::uint64_t texture_bytes{ 0 };    ///< Bytes those images copied.
    std::uint64_t texture_releases{ 0 }; ///< Texture images released this frame.
};

/**
 * @brief What ONE pass cost on the device (see FrameTiming::passes).
 *
 * @details
 * - THE ATTRIBUTION A HOST ACTUALLY ASKS FOR: "the frame took 8 ms" does not say whether the shadow pass or the
 *   lighting pass is the one to fix. `pass` is the pass' own name (`RenderPass::name`), so it matches the plan a host
 *   reads and the table a gate asserts - not a pointer, which no report can be compared against.
 * - A PASS IS TIMED FROM ITS OWN BOUNDARY TO THE NEXT ONE, and that span INCLUDES the uploads and transitions recorded
 *   between them: that work exists because the pass asked for it, so billing it to the preceding pass is the honest
 *   split. The span before the first pass (the frame's own setup) belongs to no pass and is not reported here.
 */
struct VN_GRAPHICS_API PassTiming {
    String        pass;            // The pass' name (the identity the frame carried).
    std::uint64_t gpu_micros{ 0 }; // Device time between this pass' boundary and the next.
};

/**
 * @brief What a frame cost on the DEVICE, as the backend measured it.
 *
 * @details
 * - A DIFFERENT CLOCK FROM `PassRow::record_micros` AND FROM A HOST'S WALL CLOCK: those say what the CPU spent
 *   building and recording a frame; this says how long the GPU took to run it. A HUD, a profile and a gate that
 *   judges "did this change make the frame cheaper" need both, and reading one as the other is how a CPU-side
 *   saving gets reported as a GPU-side one.
 * - WHAT IT MEASURES: the device's own timestamp pair around the frame's work (the backend's own definition of the
 *   span, which is why it is a value and not a promise of a particular pair of stages). It is the frame that just
 *   ENDED, like FrameCounters - never a running average.
 * - ABSENT IS NOT ZERO: a backend that keeps no device clock leaves `FrameReport::timing` disengaged rather than
 *   answering 0, which would read as a frame that took no time at all (the rule FrameReport states for every part).
 *   **A backend may also SAMPLE**: one that pays for timestamps only every Nth frame leaves the part disengaged on the
 *   frames it did not measure, so a host reads `timing` as "this frame was measured" and takes an average over the
 *   frames that answer, never as "the device has no clock" - the per-pass rows below come and go with it.
 */
struct VN_GRAPHICS_API FrameTiming {
    std::uint64_t gpu_micros{ 0 }; // Device time of the frame that just ended, in microseconds.

    /// Per-pass attribution, in execution order; EMPTY when the backend times only the frame (see PassTiming).
    /// An empty vector is the honest answer for a backend that keeps one clock: it makes "this backend does not
    /// attribute" distinguishable from "the passes cost nothing".
    std::vector<PassTiming> passes;
};

/**
 * @brief What one frame spent on the backend's CONTENT LOCK: how often it took it, and how often it had to wait first.
 *
 * @details
 * - THE THREE-PHASE RULE, MEASURED. A frame is meant to take the backend's content lock at its HEAD and at its
 *   COMMIT, and to resolve and record in between without holding it (see `graphics-threading.md` C3). `acquisitions`
 *   is how many times the frame's own phases took it, and `waits` is how many of those had to block - so "a steady
 *   frame costs the same handful of acquisitions whatever it draws, and never waits" is a number a host, a HUD or a
 *   test reads instead of a claim in a document.
 * - A WAIT IS NOT A DEFECT BY ITSELF: it says another engine's frame or a host verb held the lock at that moment,
 *   which is what the lock is for. A single-engine loop between frames is where zero is expected.
 * - IT COUNTS THE FRAME'S OWN ACQUISITIONS, not every acquisition of the lock: a host verb's use between frames
 *   belongs to no frame, and counting it here would make the number say something about the host's rhythm.
 * - ABSENT IS NOT ZERO, like every part of FrameReport: a backend that does not measure its content lock leaves the
 *   part disengaged rather than answering a zero that would read as "the frame never took the lock".
 */
struct VN_GRAPHICS_API FrameLocking {
    std::uint64_t acquisitions{ 0 }; ///< Content-lock acquisitions the frame's own phases took.
    std::uint64_t waits{ 0 };        ///< Those that had to block for another holder.
};

/**
 * @brief What the device's memory POOL holds, as the backend accounts it (see FrameReport::memory).
 *
 * @details
 * - WHAT IT ANSWERS: "how much memory is this device holding for me" - the pool's own byte account, which is what a
 *   HUD, a budget gate or a trim decision reads (see Features::Feature::MemoryUsage for the branch that comes first).
 * - IT IS THE WHOLE-DEVICE FIGURE, and that is why it is not the ledger: `RetentionStats::residency` counts entries
 *   per kind and totals no bytes (see `ResidencyLedger::live`), because no GPU API reports the memory a compiled
 *   pipeline occupies - a per-kind byte total could never include `Programs` while looking complete.
 * - WHAT IT IS NOT: not the whole VRAM as the driver sees it (another process may hold the rest, and Vulkan has no
 *   universal budget query), and not this frame's traffic (that is FrameUploads).
 * - `reserved_bytes` is what the pool ASKED THE DRIVER FOR (the blocks it allocated), `used_bytes` what live
 *   resources hold of those blocks; the difference is the pool's slack - alignment rounding, the tail of a block
 *   nobody has reached, blocks kept warm after a release.
 * - `free_bytes` and `largest_free_run` are the room the pool still has, the pair an out-of-memory report needs to be
 *   actionable: a refusal while both are non-zero means the room is too SHREDDED for the request, so releasing one
 *   big resource helps and releasing small ones may not.
 * - ABSENT IS NOT ZERO, like every part of FrameReport: a backend that keeps no account, and a device that is not up,
 *   leave `FrameReport::memory` disengaged rather than answering zeros that would read as "nothing is resident".
 */
struct VN_GRAPHICS_API DeviceMemory {
    std::uint64_t used_bytes{ 0 };       ///< Bytes live resources hold, NOW.
    std::uint64_t reserved_bytes{ 0 };   ///< Bytes the pool holds NOW; never below @ref used_bytes.
    std::uint64_t peak_used_bytes{ 0 };  ///< The high-water mark of @ref used_bytes since the device came up.
    std::uint64_t free_bytes{ 0 };       ///< Every free range in the pool summed.
    std::uint64_t largest_free_run{ 0 }; ///< The largest single free range; never above @ref free_bytes.
};

/**
 * @brief What a backend can say about its frames, as ONE answer (see RenderFrameExecutor::frameReport).
 *
 * @details
 * - ONE QUESTION, ONE VALUE. The three parts used to be three calls with three out-parameters and three bools, so a
 *   host asking "how is it going" made three calls and kept three "did it answer" flags beside them - and a caller
 *   that stopped after the second could not tell whether the third had been written. They are one value because they
 *   describe one backend from its own distances: the frame that just ENDED (FrameCounters, FrameUploads, FrameTiming,
 *   FrameLocking), what is RETAINED and what it cost to let go (RetentionStats), where the clock is (FrameProgress),
 *   and what the device's memory pool HOLDS (DeviceMemory).
 * - ABSENT IS NOT ZERO - that is why every part is optional. "This backend keeps no such number" and "it keeps it,
 *   and the number is 0" are different answers: an unmeasured frame must not read like an empty one, and a clock that
 *   is not kept must not read as "nothing in flight". Zeros would be a claim; a disengaged part is the silence, and
 *   it is distinguishable at the type level rather than by a flag beside it.
 * - The whole answer is asked once (RenderEngine::frameReport hands it over unchanged), so a host reads the same
 *   numbers the backend's own evidence uses instead of counting a second time from outside.
 */
struct VN_GRAPHICS_API FrameReport {
    std::optional<FrameCounters>  counters;  // The frame that just ended; disengaged when none are kept.
    std::optional<RetentionStats> retention; // Cumulative retention; disengaged when none are kept.
    std::optional<FrameProgress>  progress;  // Where the frame clock is; disengaged when none is kept.
    std::optional<FrameUploads>   uploads;   // What the frame that just ended added and dropped; disengaged when none is kept.
    std::optional<FrameTiming>    timing;    // What that frame cost ON THE DEVICE; disengaged when the clock is not kept.
    std::optional<FrameLocking>   locking;   // What it spent on the content lock; disengaged when that is not measured.
    std::optional<DeviceMemory>   memory;    // What the device's pool holds; disengaged when no account is kept.
};

VN_GRAPHICS_NS_END

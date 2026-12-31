#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief One snapshot of the content path's cumulative numbers (a frame's own delta is the difference of two).
 */
struct ContentTotals {
    std::uint64_t stream_builds{ 0 };
    std::uint64_t stream_bytes{ 0 };
    std::uint64_t program_builds{ 0 };
    std::uint64_t pipeline_builds{ 0 };
    std::uint64_t texture_builds{ 0 };
    std::uint64_t texture_bytes{ 0 };
    /// The cache lock's cumulative numbers: the frame's own use of the lock is the difference of two (see FrameLocking).
    std::uint64_t cache_lock_acquisitions{ 0 };
    std::uint64_t cache_lock_waits{ 0 };
};

/**
 * @file DeviceReports.hpp
 * @brief THE REPORT VALUES THE DEVICE HANDS OUT: one definition per value, shared by the unit that owns the numbers and
 *        the `Device` facade that answers them.
 *
 * @details
 * - WHY THEY LIVE HERE (`G1` / `G4`): each of these values used to be declared twice - once in the unit that owns the
 *   facts (`DeviceCore` / `FrameDriver`) and once in `Device` - with a field-by-field copy in `DeviceReport.cpp`
 *   between them. A new field then had to be added in two places, and a forgotten line in the copy dropped it silently;
 *   one definition is both the owner's snapshot and the report a host reads.
 * - A REPORT IS A VALUE OF A MOMENT, read under the owner's lock or the device gate: `ContentCacheCounters` and
 *   `RecordingNumbers` are cumulative, `RetirementNumbers` describes the park queue now, and `PipelineCacheReport`
 *   survives `shutdown()` because the save happens as the session ends.
 */

/**
 * @brief The recorder's cache witnesses (see `FrameDriver::ScratchNumbers` and `ContentCaches::Numbers`): what the cost
 *        model actually did.
 */
struct ContentCacheCounters {
    std::uint64_t ring_builds{ 0 }; ///< Uniform rings created, cumulative (one in a steady session).
    std::uint64_t set_builds{ 0 };  ///< Descriptor sets BUILT, cumulative - a cache miss, not a draw.
    std::uint64_t sets_live{ 0 };   ///< Descriptor sets cached NOW.
    /// CACHE LOCK ACQUISITIONS, cumulative (see ContentCaches::lockAcquisitions). THE WITNESS FOR "THE RECORDING PATH
    /// TAKES NO CACHE LOCK": a frame resolves its content once at its head, so this number grows with FRAMES and with
    /// host verbs, never with the draw packets inside a frame.
    std::uint64_t cache_lock_acquisitions{ 0 };
    /// How many of those had to WAIT for another holder (see ContentCaches::lockWaits): zero in a steady single-engine
    /// loop, and the number a regression in the three-phase rule moves first.
    std::uint64_t cache_lock_waits{ 0 };
};

/**
 * @brief What the park queue holds: the releases waiting for the frame that could still name them.
 *
 * @details
 * - A RELEASE IS TWO FACTS, and residency answers only the first: the cache forgets an entry at once (so the residency
 *   numbers drop and the next frame uploads it again), while the Vulkan objects behind it live until the completion
 *   watermark has passed every frame that could still read them. Without this pair a test cannot tell "destroyed" from
 *   "handed over to the queue".
 * - `device_waits` must stay 0 on a session whose queue is armed: a non-zero number means a release could not be parked
 *   and the device was idled instead (see `RetirementQueue::parkingAvailable`).
 */
struct RetirementNumbers {
    std::uint64_t pending{ 0 };      ///< Releases waiting for their frame to be proven complete.
    std::uint64_t released{ 0 };     ///< Releases the queue has run, cumulative.
    std::uint64_t device_waits{ 0 }; ///< Destructive idles taken because parking was unavailable.
};

/**
 * @brief WHAT THE RECORDING PATH SPENT: the dependencies it stated, the barriers inside them, the state commands it
 *        issued and the regions it named.
 *
 * @details
 * - THE WITNESSES FOR RECORDING PROPERTIES THAT WOULD OTHERWISE BE COMMENTS (`G11`, and §2.4's "an optimisation
 *   without a witness has not landed"):
 *   * `barrier_dependencies` / `barriers` - a pass' entry is ONE dependency carrying its attachments (see
 *     `BarrierTally`), so a seven-attachment pass states one command with seven barriers in it; an implementation
 *     that stops batching grows the first number and leaves the second alone.
 *   * `state_commands` - a state change is one command and a repeated state is none (see `ContentDraw`'s shadow), so
 *     this number grows with distinct state, not with the draws that share one.
 *   * `buffer_binds` - vertex and index buffer bindings are shadowed by the same rule: a repeated stream set is no
 *     second `vkCmdBindVertexBuffers` / `vkCmdBindIndexBuffer`.
 *   * `material_packs` - one material block is packed per resolved material entry per frame, not per draw (see
 *     `ContentDraw` and `FrameHead::Material`), so repeated chunk draws share one material slice and one pack.
 *   * `content_set_reuses` - a content descriptor set is looked up once per frame material entry and shadow pair, then
 *     reused by the later draws of that pass (see `ContentDraw`), so repeated material draws skip the per-draw
 *     five-slot set key and cache lookup.
 *   * `program_resolutions` / `pipeline_resolutions` - the frame head memoizes compiled programs per head and variant
 *     and content / full-screen pipelines per head and recipe (see `ContentPlanner::programResolutions` /
 *     `pipelineResolutions`), so a frame with thousands of chunk placements sharing a program and vertex layout
 *     resolves each once per head rather than once per command; a refused recipe is a memo result too.
 *   * `debug_labels` - the frame names itself and every pass to a capture tool (see `Device::debugMarkers`).
 * - CUMULATIVE, like `ContentCacheCounters`: a case takes the delta around a frame.
 */
struct RecordingNumbers {
    std::uint64_t barrier_dependencies{ 0 }; ///< `vkCmdPipelineBarrier2` calls the frame path recorded.
    std::uint64_t barriers{ 0 };             ///< Barriers those calls carried (image and buffer barriers alike).
    std::uint64_t state_commands{ 0 };       ///< `vkCmdSet*` calls the recorder issued.
    std::uint64_t buffer_binds{ 0 };         ///< `vkCmdBindVertexBuffers` / `vkCmdBindIndexBuffer` calls the recorder issued.
    std::uint64_t descriptor_binds{ 0 };     ///< `vkCmdBindDescriptorSets` calls the recorder issued.
    std::uint64_t material_packs{ 0 };       ///< `VineMaterialBlock`s packed, cumulative (one per material entry per frame).
    std::uint64_t content_set_reuses{ 0 };   ///< Content descriptor sets reused from the frame's material state.
    std::uint64_t program_resolutions{ 0 };  ///< Program lookups that reached `ContentPrograms::ensureProgram`.
    std::uint64_t pipeline_resolutions{ 0 }; ///< Pipeline lookups that reached `ContentPrograms::ensureContentPipeline` / `ensureFullscreenPipeline`.
    std::uint64_t geometry_memo_probes{ 0 }; ///< Slots inspected by the frame admissions geometry memo (cumulative).
    std::uint64_t debug_labels{ 0 };         ///< Debug-utils regions the frame path opened.
    std::uint64_t batches{ 0 };              ///< Batch recipes that issued at least one indirect run.
    std::uint64_t batch_runs{ 0 };           ///< Indirect batch runs recorded.
    std::uint64_t indirect_draws{ 0 };       ///< Indirect draw commands (`vkCmdDraw*Indirect`) recorded.
    std::uint64_t batch_records{ 0 };        ///< Batch records issued through indirect runs.
    std::uint64_t fallback_draws{ 0 };       ///< Legacy draws recorded from batch packets for host programs.
    std::uint64_t batch_buffer_bytes{ 0 };   ///< Bytes of the most recent frame's batch data.
    bool          batch_buffer_direct{ false }; ///< The batch buffer is host-writable in place (no staging copy/barrier).
};

/**
 * @brief What the persisted pipeline cache did for this session (see `PipelineCacheFile`).
 *
 * @details
 * - THE EVIDENCE FOR A WARM START: `loaded_bytes` is a cache this session REUSED, `saved_bytes` one it produced for
 *   the next, and `discarded` says a file was there and refused - another device or driver, a corrupt file, an empty
 *   one. Without these numbers "the cache is not helping" and "the cache is not wired" look the same.
 * - IT SURVIVES `shutdown()`: the save happens while the session ends, so the numbers stay readable until the next
 *   `initialize()` starts a fresh report (the same rule `FrameReport::timing` follows per frame).
 */
struct PipelineCacheReport {
    bool          persisted{ false };      ///< A cache directory was stated at creation (nothing is written without one).
    bool          discarded{ false };      ///< A file was there and refused (see PipelineCacheRefusal).
    std::uint64_t loaded_bytes{ 0 };       ///< Bytes accepted from the file and handed to `vkCreatePipelineCache`.
    std::uint64_t saved_bytes{ 0 };        ///< Bytes written when the session ended (0 when there was nothing to save).
    bool          hits_measured{ false };  ///< This device answers pipeline creation feedback, so `cache_hits` means something.
    std::uint64_t cache_hits{ 0 };         ///< Pipelines the driver served FROM the cache (see hits_measured).
    bool          preload_handed{ false }; ///< A previous session's blob was handed to `vkCreatePipelineCache`.
    bool          preload_refused{ false }; ///< The driver refused it (a corrupt cache; drivers differ in checking).
};

VN_BACKEND_VK_NS_END

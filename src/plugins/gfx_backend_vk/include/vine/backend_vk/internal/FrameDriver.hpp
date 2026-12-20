#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentDraw.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentPlanner.hpp>
#include <vine/backend_vk/internal/FrameBuilds.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>
#include <vine/backend_vk/internal/FrameRecording.hpp>
#include <vine/backend_vk/internal/FrameScratch.hpp>
#include <vine/backend_vk/internal/TargetTable.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/FrameGate.hpp>
#include <vine/graphics/FrameReport.hpp>
#include <vine/graphics/PrepareReport.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/ReportOnce.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;
struct ContentTotals;

/**
 * @brief What ONE frame did: its counters, what it built and how long it took on the device.
 *
 * @details
 * - IT LIVES WITH THE FRAME DRIVER (`FrameDriver`), not with the device: `counters` / `uploads` describe the
 *   frame that just ended, and a second driver keeps its own. `progress` is a delta of the device's cumulative numbers,
 *   which is why closing the books reads both.
 * - `uploads` stays disengaged until a frame has run: an unmeasured frame must not read like an empty one.
 */
struct FrameBooks {
    vn::graphics::FrameCounters               counters{};
    vn::graphics::FrameProgress               progress{};
    std::optional<vn::graphics::FrameUploads> uploads;
    /// What the last frame cost on the device (see FrameTiming): DISENGAGED until a frame's own fence made a sampled
    /// pair readable, so a frame that did not run (or was not sampled) answers "not measured", never a stale number.
    std::optional<vn::graphics::FrameTiming> timing;
    /// What the last frame spent on the cache lock (see FrameLocking); engaged from the first frame that ends.
    std::optional<vn::graphics::FrameLocking> locking;
};

/**
 * @brief ONE FRAME DRIVER: the command machinery a frame needs, its books, and the gate that makes them safe.
 *
 * @details
 * - WHAT IT OWNS, and why that is not the device's: a command pool, the fence a frame is waited on, the timestamp pool
 *   its GPU time is read from, its frame scratch, its recorder and head, the recording state, its books and the
 *   `FrameGate` that turns "one frame at a time" from a sentence into a check. Every one of those is written WHILE A
 *   FRAME RUNS and means nothing between frames - the definition of per-session state (see
 *   `.ai/design/graphics-sessions.md`).
 * - WHAT IT DOES NOT OWN: the Vulkan device and queue, the memory pool, the content caches, the targets, the clock and
 *   the park queue. Those belong to the device (`DeviceCore`) and are shared by every session it will ever hand out;
 *   this type borrows the core through `owner`.
 * - THE FRAME VERBS ARE HERE: `executeFrame` / `prepareFrame` / `frameReport` run a frame of THIS driver, and the
 *   device's `executor()` is its own driver. A host that asks for another driver gets another `FrameDriver`, so two
 *   engines' frames may record and submit at the same time - each over its own machinery and the device's shared
 *   caches and target tables (see `.ai/design/graphics-sessions.md`).
 * - THE DEVICE OWNS IT AND DESTROYS ITS OBJECTS (`DeviceCore`): the objects need the device's entry points and an idle
 *   queue, and `shutdown()` is the one place that has both. `create()` / `destroy()` are idempotent and manage only the
 *   driver's own Vulkan objects.
 *
 * @warning One frame at a time per driver, CHECKED (`FrameGate`): a second thread waits, a re-entrant call is refused.
 */
class VN_BACKEND_VK_API FrameDriver final : public vn::graphics::RenderFrameExecutor {
  private:
    /// The device whose services this driver borrows (it owns this object, so it outlives it). Declared FIRST so the
    /// `recorder` member can borrow the device's caches while this object is being constructed.
    DeviceCore& owner;

  public:
    /**
     * @brief What `create()` refused, so the device can report which object never came up.
     */
    enum class CreateRefusal : std::uint8_t
    {
        Ok,            ///< Both objects exist (or already existed).
        NoDevice,      ///< There is no Vulkan device to create them on.
        CommandPool,   ///< `vkCreateCommandPool` refused.
        CommandBuffer, ///< `vkAllocateCommandBuffers` refused.
        Fence,         ///< `vkCreateFence` refused.
    };

  public:
    explicit FrameDriver(DeviceCore& owner_device) noexcept;

    FrameDriver(const FrameDriver&)            = delete;
    FrameDriver& operator=(const FrameDriver&) = delete;

  public:
    /**
     * @brief What one pass walk is FOR (see claimPasses): a recorded frame, or a warm-up's build.
     */
    enum class PassMode : std::uint8_t
    {
        Record,  ///< `executeFrame`: acquire the window's image, count what runs, open a rendering instance per pass.
        Prepare, ///< `prepareFrame`: build what a later frame needs, acquiring and presenting nothing.
    };

    /**
     * @brief What a pass walk answered (see claimPasses).
     */
    enum class PassWalk : std::uint8_t
    {
        Ready,      ///< At least one pass was claimed (see FrameHead::passes); the window's image, if any, is held.
        Nothing,    ///< No pass this device can run; an acquired image has already been given back.
        DeviceLost, ///< The device was lost while acquiring the window's image: the frame is over.
    };

  public:
    vn::graphics::PresentOutcome executeFrame(const vn::graphics::FrameDescription& frame, vn::graphics::PresentTarget* present_to) override;
    vn::graphics::PrepareReport  prepareFrame(const vn::graphics::FrameDescription& frame, vn::graphics::PresentTarget* present_to) override;
    vn::graphics::FrameReport    frameReport() const noexcept override;
    /**
     * @brief The default content program is a FRAME setting (see RenderFrameExecutor): this driver keeps its own, so two drivers handed out by one device may
     *   shade program-less content differently (`C8`).
     */
    void setDefaultContentProgram(vn::sptr<const vn::graphics::ShaderProgram> program) override;

    /** @brief Creates the objects a frame needs (idempotent; safe again after `destroy()`). */
    [[nodiscard]] CreateRefusal create() noexcept;

    /**
     * @brief Creates this driver's frame scratch over the device's layouts (after the caches exist).
     *
     * @details
     * - A SEPARATE STEP, because the scratch borrows the three descriptor-set layouts and those belong to
     *   `Device::initialize`'s content step: `create()` runs first (command pool, fence, clock window), the caches are
     *   built next, and this is called immediately after them.
     *
     * @return true when the descriptor pool and the uniform ring exist.
     */
    [[nodiscard]] bool createScratch() noexcept;

    /** @brief Destroys them (idempotent): the device is idle and nothing can still name them. */
    void destroy() noexcept;

    /**
     * @brief Gets this driver's texture-upload batch: the id the image cache releases when THIS driver's fence passed.
     *
     * @details
     * - ONE BATCH PER DRIVER (`C2`): a frame and its warm-up record their copies into the same book and wait on the
     *   same fence, so the batch whose completion publishes them is the driver's.
     *
     * @return `clock_window + 1`, so a driver's batch is never 0 ("nobody") and two drivers never share one.
     */
    ContentImages::BatchId uploadBatch() const noexcept
    {
        return static_cast<ContentImages::BatchId>(clock_window) + 1U;
    }

    /**
     * @brief Makes the clock's query pool hold at least @p needed queries, recreating it when it does not.
     *
     * @details
     * - GROWING IS A BETWEEN-FRAMES ACT: this driver submits and waits inside `executeFrame`, so when this runs no
     *   command buffer names the old pool. The pool is therefore sized by the LARGEST frame seen so far, not by a
     *   guessed maximum - a frame with more passes pays one recreate, once.
     * - A device that cannot create the pool keeps `timestamps == false`, and the report answers timing DISENGAGED
     *   rather than a fabricated zero (see FrameTiming).
     *
     * @param needed Queries the next frame needs (2 + passes + 1).
     * @return true when the pool holds at least @p needed queries.
     */
    [[nodiscard]] bool ensureTimestampQueries(std::uint32_t needed) noexcept;

    /**
     * @brief Closes one frame's books: what the frame built is the difference from @p before.
     *
     * @param before   The content numbers when the frame opened.
     * @param counters The frame's own recording counters (passes, draws).
     */
    void closeFrameBooks(const ContentTotals& before, const vn::graphics::FrameCounters& counters) noexcept;

  public:
    /**
     * @brief Claims the passes this frame will run, and states WHAT EACH ONE DRAWS INTO.
     *
     * @details
     * - ONE WALKER FOR BOTH FRAME VERBS (`G1` / `G5`). "Which passes can this device run" and "which claims does each
     *   pass take" used to be answered twice - once for a recorded frame, once for a warm-up - and the warm-up's copy
     *   had already lost three of the four claims (the depth LENDER, a full-screen source, a declared input). A pass
     *   walk is one rule, so it is one function, and @p mode states only what the WALKER does with its answer.
     * - WHAT IT CLAIMS, AND WHY EACH ONE. The target a pass draws into (rebuilding a target is the claim holder's verb);
     *   every target it SAMPLES (a full-screen source, a declared input - the sampler takes the same lease the drawer
     *   does); and the LENDER of a borrowed depth (two drivers writing one image is what a claim prevents, and the
     *   lender's ONE layout record would otherwise be written from two threads). A lost claim skips THAT pass, reports
     *   once per episode, and leaves the rest of the frame running.
     * - THE WINDOW'S IMAGE IS ACQUIRED HERE, in @ref PassMode::Record only, and the walk GIVES IT BACK on every answer
     *   that is not @ref PassWalk::Ready: an acquire is a pair with a present, and a walk that claimed no pass has
     *   nothing that would present it.
     * - IT WRITES THE FRAME FACTS INTO @p head (`FrameHead::Pass`: the entry, the draw, the pass target) and counts what
     *   the frame states it ran (`FrameCounters`, from the frame's SHAPE - a pass with no effect is not a scope).
     *
     * @param frame      The frame whose passes to claim (borrowed).
     * @param window     The presenter this device handed out (see resolvePresenter), or null for no window.
     * @param mode       Whether this walk is for a recorded frame or a warm-up.
     * @param claims     This frame's target claims (the caller owns it and its release point).
     * @param head       Receives one slot per runnable pass, in the frame's order.
     * @param recording  Receives the frame's own state (window, counters, refusals).
     * @return @ref PassWalk::Ready with at least one pass claimed, @ref PassWalk::Nothing, or @ref PassWalk::DeviceLost.
     */
    PassWalk claimPasses(const vn::graphics::FrameDescription& frame,
                         WindowTarget* const                   window,
                         PassMode                              mode,
                         TargetTable::Claims&                  claims,
                         FrameHead&                            head,
                         FrameRecording&                       recording) noexcept;

    /**
     * @brief Resolves the frame's READ SET - each full-screen packet's source record and each pass' shadow map - into
     *        the claimed pass slots.
     *
     * @details
     * - ONE RESOLUTION PER FRAME, WITH THE WRITE SET (`K7`, review 9). `claimPasses` already CLAIMS what a pass reads
     *   (a full-screen source, a declared input), so another driver cannot draw into it meanwhile; what it did not do is
     *   KEEP the record, so the record loop asked the target map again - per pass and per source, under the map's lock,
     *   on the one path the head/record split exists to keep lock-free - and a release landing between the claim and
     *   that second call took the picture away from a frame that had already claimed it.
     * - IT RUNS AFTER THE WHOLE WALK, not inside it, because two facts are frame-wide: the record an earlier pass
     *   samples may be the one a LATER pass' `ensure` built (a ping-pong pass reads last frame's picture), and a depth a
     *   LATER pass lends decides whether an EARLIER pass' declared input is a sampleable map (`lent_depths`).
     * - THE PASS SLOT OWNS WHAT IT RESOLVED (`FrameHead::Pass::sources` / `shadow_map`), so the park keeps the record
     *   alive until the frame ends and the record loop reads values instead of the table.
     *
     * @param head      The claimed passes (their read slots are filled).
     * @param recording The frame's state: the lends are collected here first, and the read set is resolved against them.
     */
    void resolveReadSet(FrameHead& head, FrameRecording& recording) noexcept;

    /**
     * @brief Resolves @p present_to to a window THIS device handed out, or null.
     *
     * @details
     * - WHAT IT ANSWERS: the target whose acquired image a pass that names no target draws into. A frame that names no
     *   presenter presents nowhere (a first-class state: an offline bake); one that names a target this device never
     *   handed out is a wiring defect each verb reports its own way.
     * - THE SURFACE LIST IS PROTECTED BY THE BODY GATE (see DeviceCore): every caller of this holds at least a SHARED
     *   lease, and every writer holds it EXCLUSIVE.
     *
     * @param present_to The target the frame named, or null.
     * @return The window, or null when the frame names none or a foreign one.
     */
    [[nodiscard]] WindowTarget* resolvePresenter(vn::graphics::PresentTarget* present_to) const noexcept;

    /**
     * @brief Resolves every claimed pass' plans and texture uploads, under ONE hold of the cache lock.
     *
     * @details
     * - THE ONE RESOLUTION POINT (`R23`): a frame and a warm-up ask the caches the same question through this call, so
     *   a warm-up cannot build something the frame would not ask for - and a texture a warm-up uploaded is found
     *   resident by the frame that follows.
     * - EVERY UPLOAD IS RECORDED HERE, into this driver's command buffer, BEFORE any rendering instance begins (see
     *   C5): a buffer-to-image copy and its layout transition are not legal inside one. The warm-up's batch buffer is
     *   the same buffer, which is why it must be begun before this call.
     * - THE DEFAULT PROGRAM IS A VALUE FOR ONE RESOLUTION (see program_mutex): a host may announce another one while
     *   this runs, and a plan that read the field twice could compile two variants of one answer.
     *
     * @param head         The claimed passes (their plans are filled) and the frame-level texture facts.
     * @param frame_builds This frame's geometry admissions (see FrameBuilds).
     */
    void resolveFrameHead(FrameHead& head, FrameBuilds& frame_builds) noexcept;

  public:
    VkCommandPool command_pool{ VK_NULL_HANDLE };
    ///
    /// THE FRAME'S COMMAND BUFFER, and therefore the driver's: a frame BEGINS it (the pool resets it), records into it
    /// and submits it - one buffer per driver, one frame at a time, exactly like the fence and the query pool beside it
    /// (`G1`: the frame machinery is one object's). Allocating one per frame was a driver call pair per frame and a
    /// failure branch a host could do nothing about.
    VkCommandBuffer commands{ VK_NULL_HANDLE };
    VkFence         completion{ VK_NULL_HANDLE };
    /// The GPU clock's query pool for THIS driver's frames (see ensureTimestampQueries).
    VkQueryPool   timestamp_pool{ VK_NULL_HANDLE };
    bool          timestamps{ false };
    std::uint64_t clock_frames{ 0 }; ///< Frames this driver has begun (the sampling counter).
    std::uint32_t timestamp_queries{ 0 };
    ///
    /// THE BOOKS THIS FRAME IS WRITING, owned by the thread that runs the frame (see FrameBooks): the frame body
    /// increments them as it goes - a submit, a fence, a present, a clock read - and `closeFrameBooks` publishes the
    /// whole value as the frame's answer. A host never reads this field.
    FrameBooks books{};
    ///
    /// THE FRAME'S ANSWER TO "HOW DID IT GO", as the host reads it (see frameReport): the last CLOSED frame's books,
    /// copied out under `books_mutex` by `closeFrameBooks`. It exists because the alternative is what this backend did
    /// before - a host reading the live `books` while the frame thread incremented them - and "read it only after
    /// waitForFrame" was a rule every host had to know, with nothing in the interface saying so (`G7`: the frame's
    /// numbers are the frame's answer, so they are published with it, exactly like PresentRecord and the pass costs).
    FrameBooks answered_books{};
    /// Guards `answered_books`; the frame thread writes it once per frame, any host thread reads it.
    mutable std::mutex books_mutex{};
    /// The program content without one of its own is drawn with, taken as a VALUE when it was announced.
    vn::sptr<const vn::graphics::ShaderProgramDescription> default_program{};
    /// Guards `default_program`: a host may announce a program while this driver's frame reads it (S6c-2).
    mutable std::mutex program_mutex{};
    ///
    /// THIS DRIVER'S CONTENT EPISODES (see ReportOnce): a frame it ran that could not record or prepare something says
    /// so once per episode. They are per DRIVER because two drivers' frames may both be in flight - one shared flag
    /// would let one engine's refusal silence the other's, and would be a data race besides.
    vn::graphics::ReportOnce content_report{};
    /// A draw this driver recorded announced more typed lights than the light block carries (`LightAbi.hpp`'s
    /// `kMaxLights` note promises ONE `ChannelIgnored` per episode, and this is that episode). It is separate from
    /// `content_report` because a dropped light is not a skipped draw: the frame still runs, so the refusal episode must
    /// not be held open by it. Re-armed by a frame whose draws all fit (see `executeFrame`).
    vn::graphics::ReportOnce lights_report{};
    /// This driver ran a frame with no pass it could serve.
    vn::graphics::ReportOnce no_targets_report{};
    /// The ONE-FRAME-AT-A-TIME gate: one per driver, which is what will make two of them concurrent (see FrameGate).
    vn::graphics::FrameGate frames{};
    /// The episode of "a frame was started from the thread that already drives one".
    vn::graphics::ReportOnce frame_reentry_report{};
    /// Debug-utils regions this driver opened, cumulative (see Device::recordingNumbers).
    std::uint64_t debug_labels{ 0U };
    ///
    /// The targets whose claim conflict was already reported in this episode (see TargetTable): a pass that
    /// lost its target says so ONCE, and a frame/prepare that completes without a conflict ends the episode.
    std::unordered_set<const vn::graphics::RenderTarget*> claim_conflicts{};
    /// This driver's clock window: the id its completion evidence is reported under (see DeviceClock).
    vn::graphics::FrameDriverId clock_window{ 0 };
    bool                        clock_window_live{ false };

  public:
    /**
     * @brief THIS DRIVER'S frame scratch: the uniform ring its draws write constants into, and the descriptor pool
     *        (with the set cache) they bind.
     *
     * @details
     * - IT IS THE DRIVER'S, NOT THE DEVICE'S (`G1`, and `.ai/design/graphics-sessions.md` §3.1.3): two frames' slices
     *   must not interleave, while the CACHES (compiled programs, uploaded streams, pipelines) are exactly what a
     *   second driver wants to share. `createScratch()` builds it once the device's layouts exist.
     */
    FrameScratch scratch{};
    /// THIS DRIVER'S recorder: turns one draw description into commands, over the device's caches and `scratch`.
    /// It owns neither, and it is constructed after both are in place (see the constructor).
    ContentDraw recorder;
    /// THIS DRIVER'S frame-head resolver: resolves a frame's commands and draws into plans over the device's caches.
    /// It owns nothing (the three units are the caches') and is constructed beside the recorder.
    ContentPlanner planner;
    ///
    /// THE FRAME HEAD'S ANSWERS (see FrameHead): one entry per runnable pass, reused across frames. The recording
    /// path takes no cache lock because everything it reads was resolved into this value (S6c).
    FrameHead frame_head{};
    ///
    /// WHAT THIS FRAME TRACKS ABOUT ITS OWN RECORDING (see FrameRecording): what it claimed, what it moved, what it
    /// lends and the clock's sample buffer - cleared per frame, kept in capacity.
    FrameRecording recording{};
    ///
    /// WHAT THE RECORDING PATH SPENT, cumulative: the dependencies it stated and the barriers inside them (see
    /// `RecordingTally`). The witness for "a pass' entry is ONE dependency" (see Device::recordingNumbers).
    RecordingTally barrier_tally{};
    /// THIS DRIVER'S RESIDENCY BOOK, REUSED ACROSS FRAMES: one frame's admissions, claims, copies and borrows keep
    /// their storage between frames, so a steady frame allocates nothing here. `begin()` opens it and the guard on
    /// every frame path calls `clear()`, which is also where an early return withdraws an unresolved claim.
    FrameBuilds frame_builds{};
};

VN_BACKEND_VK_NS_END

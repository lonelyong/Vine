#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/backend_vk_global.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ReportEpisodes.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/graphics/Diagnostics.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ReportOnce.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE DEVICE'S OFF-SCREEN TARGETS, as one object: the map, the objects a host target became, the per-frame
 *        claims two drivers contend for, and the release that parks what it removed.
 *
 * @details
 * - WHY ONE OBJECT (`G1` / `G5`). A target's lifetime used to be three owners: the device's map,
 *   a claim table that decided who may build or write it, and the `TargetObjects` record that holds the images. "Who
 *   may build / change / release this target" could not be answered without reading all three. Here the table IS the
 *   answer: one lock for the map, one set of claim books, one release path - and `Device` only forwards.
 * - WHAT IT OWNS. The map from the host's `RenderTarget` (its address is the identity a frame names) to the
 *   `TargetObjects` the device built for it, the claim books (`claimed` / `refused` / `released` / `live`), and the
 *   refusal episodes a build can speak through (`ensure`).
 * - WHAT IT DOES NOT OWN. The Vulkan device, queue and memory pool (borrowed through `open`), and the park queue a
 *   released record goes to (borrowed as `Park`): whether an image may really be destroyed is dated against the
 *   device's completion watermark, which is the device's submission timeline, not the table's. `release` removes the entry and hands
 *   the record to `Park` in one call, so "the target is gone" and "the image is parked" cannot be done apart.
 * - THE CLAIM IS NOT A LEASE (`C5`). `claim(driver)` hands out a `Claims`, and `Claims::claim(target)` answers false
 *   when another driver holds it, so the caller SKIPS that pass (`T5`). Nobody waits: a conflict is a local per-pass
 *   decision, so one contended target cannot fail a whole frame (`G7`). The word is not `Lease`: a lease was the
 *   liveness probe (`graphics-threading.md` 2.22, now a `wptr`), and this type is mutual exclusion, the opposite
 *   promise - one word for both taught readers a false friend (`G6`).
 * - THE RELEASE POINT IS THE CLAIMS' DESTRUCTOR (`P3`): a frame has many early returns, and the one that forgot to
 *   release by hand would hold the target until the process exits.
 * - TWO LOCKS, ONE OWNER. The map and the claims keep separate mutexes because they answer different questions:
 *   `ensure` holds the map lock while it creates images, and another driver's per-pass `claim` must not wait behind
 *   that build (S6c-2: two drivers record at the same time). Both locks live HERE, which is what "one table" means.
 * - THREADS. `ensure`, `lookup`, `release`, `drain` and every claim verb are safe to call from any thread;
 *   `open` / `close` are the device's, between sessions.
 *
 * @warning `lookup` answers a borrowed record: it stays alive until `release` hands it to the park, and a release may
 *          run while a frame records (R6) - which is why the entry is a `shared_ptr` and the park keeps it, not the map.
 *
 * @see `.ai/design/graphics-sessions.md` §2.5 (the claim rule), §3.1.5 (F5); `.ai/design/vk-backend.md`.
 */
class VN_BACKEND_VK_API TargetTable final {
  public:
    /// @brief Identity of a target: the address of the host's `RenderTarget` (the identity a frame names).
    using Target = const void*;

    /**
     * @brief What the table builds through; null while no session is up.
     *
     * @details
     * - Borrowed, never stored past `close()`: the device owns these, and they die before it does.
     */
    struct Device {
        VkDevice                device{ VK_NULL_HANDLE };  ///< The logical device.
        const VolkDeviceTable*  table{ nullptr };          ///< Its entry points (volk's per-device table).
        MemoryAllocator*        allocator{ nullptr };      ///< The pool every attachment asks for a slice.
    };

    /**
     * @brief The device facts a build compares a request against (read once at `open`).
     *
     * @details
     * - `supported_sample_counts` is the BIT SET the colour and depth attachments both offer; a request is refused
     *   against it rather than lowered (ADR-2026-11-14-sample-count-refused-not-lowered).
     * - EVERY DEFAULT BELOW IS THE FLOOR VULKAN GUARANTEES, NEVER A CEILING THE API ALLOWS: a table that was never
     *   handed a device's answer must under-promise (refuse what the device might serve) instead of accepting what it
     *   may not (`G4`). The API ceiling is not a substitute for the device's own number.
     */
    struct Limits {
        std::uint32_t supported_sample_counts{ VK_SAMPLE_COUNT_1_BIT }; ///< The counts both attachments offer.
        bool          depth_resolve_supported{ false };                 ///< A multisampled depth can be resolved the way this backend states it (`sample0`).
        /// Bit `1u << static_cast<std::uint32_t>(format)` for every colour format the device can build (see `buildableColorFormats`).
        std::uint32_t buildable_color_formats{ 0U };
        /// The DEVICE's `maxColorAttachments` (see `Capabilities::limits.max_color_attachments`): Vulkan guarantees
        /// only 4, so the API's `kMaxColorAttachments` is a ceiling on this value, never a substitute for it - and the
        /// default is that guaranteed 4, never the API's 8.
        std::uint32_t max_color_attachments{ 4U };
        /// The largest width or height a build accepts (see `Capabilities::limits.max_target_extent`): the smallest of
        /// the device's image, framebuffer and viewport dimensions; the default is Vulkan's guaranteed 4096.
        std::uint32_t max_target_extent{ 4096U };
    };

    /**
     * @brief The table's claim books: what it answers now and what it has answered over its lifetime.
     *
     * @details
     * - `live` is a question about NOW; the rest are cumulative, so a test can tell "the target is free" from "a
     *   release is what freed it".
     */
    struct Numbers {
        std::uint64_t claimed{ 0 };  ///< First claims, cumulative (a repeat by the holder is not a new claim).
        std::uint64_t refused{ 0 };  ///< Conflicts answered, cumulative (the pass was skipped).
        std::uint64_t released{ 0 }; ///< Claims given back, cumulative.
        std::uint64_t live{ 0 };     ///< Targets held by some driver now.
    };

    /// @brief How a refusal reaches the device's diagnostic route (see Device::reportDiagnostic).
    using Report = std::function<void(const vn::graphics::RenderDiagnostic&)>;
    /// @brief Where a released record goes instead of being destroyed: the device's park queue.
    using Park = std::function<void(std::shared_ptr<TargetObjects>)>;

    /**
     * @brief What the table has for a target, as a VALUE: the shape its attachments were built for, and whether a
     *        pass has drawn into them.
     *
     * @details
     * - WHY A VALUE AND NOT THE RECORD (`G10` / `G11`). A reader that wants a target's facts without
     *   waiting for the frames in flight (a readback's no-wait refusals) used to borrow the record from `lookup` and
     *   read its fields. That borrow cannot be made safe by documentation: `ensure` MUTATES the record in place (a
     *   resize rewrites `desc`, a rebuild destroys and recreates the attachments), `release` / `drain` hand it to the
     *   park, and the park destroys it outside the table - so a field load may overlap a rebuild or a destroy.
     *   `peek` reads those fields ONCE, under the lock every writer takes, and hands out a copy: the caller never
     *   holds a piece of another thread's record.
     * - THE FORMATS ARE THE ENGINE'S SPELLING, because the policies that read them are engine questions - "is this
     *   attachment RGBA8?", "may this depth format be read?" (see Readback.hpp) - and one spelling for one fact is
     *   what keeps the answer from depending on which side of the seam it was asked on.
     * - STALENESS POINTS ONE WAY: the frame body writes that bit on the record path, so @ref fresh can be one pass
     *   old - a stale `true` turns a readable target into "not ready yet" (a retry), never the other way round. A
     *   reader that turns this value into a refusal is answering a hint; the authoritative answer is re-derived
     *   under the frame gate, where no body runs.
     */
    struct Peek {
        bool                                  built{ false };         ///< The attachments exist (see TargetObjects::built).
        bool                                  fresh{ true };          ///< No pass had drawn into that set when this value was taken.
        bool                                  sampled_depth{ false }; ///< The depth was declared readable (TargetDesc::sampled_depth).
        bool                                  borrowed_depth{ false }; ///< The depth attachment borrows another target's image (see TargetObjects::borrowsDepth).
        RenderPassCompatibility shape{};                ///< The shape they were built for; empty when @ref built is false.
    };

    /**
     * @brief One frame's CLAIMS: `claim` takes a target, the destructor gives every one of them back.
     *
     * @details
     * - MUTUAL EXCLUSION, NOT LIVENESS (see the class note): this is a lock with an owner, and a `wptr` is the
     *   liveness handle it deliberately is not.
     * - MOVING IS THE ONLY TRANSFER. The obligations move with the object; a moved-from set holds nothing.
     * - `release` exists for a pass that is finished with its target early; the frame end does the rest.
     */
    class Claims final {
      public:
        /** @brief Builds an unbound claim set ("I own nothing"). */
        Claims() noexcept;

        /** @brief Takes over @p other's claims; @p other is left holding nothing. */
        Claims(Claims&& other) noexcept;

        /** @brief Releases this set's claims, then takes over @p other's. */
        Claims& operator=(Claims&& other) noexcept;

        /** @brief Releases every target this set still holds (see the class note: this is `P3`'s release point). */
        ~Claims();

        Claims(const Claims&)            = delete;
        Claims& operator=(const Claims&) = delete;

        /**
         * @brief Opens this set for one frame's claims, keeping the claim storage and releasing anything a previous frame left.
         *
         * @details
         * - THE REUSE VERB (`G10`): a `FrameDriver` holds one claim set and calls this at each frame start, so the
         *   held-target vector keeps its capacity instead of allocating once per frame.
         * - Any claims still held from an earlier frame are given back first, so a caller that starts a frame over a
         *   leaked set still honours `P3`'s release rule.
         *
         * @param table  The table the claims are taken from.
         * @param driver The asking frame driver (see FrameDriverId).
         */
        void open(TargetTable& table, FrameDriverId driver) noexcept;

        /**
         * @brief Gives back every held target now and keeps the storage for the next @ref open.
         *
         * @details
         * - The destructor calls this, and a reusable set calls it at frame end so every early return releases its
         *   claims while the vector keeps its capacity. The set is unbound afterwards and claims nothing.
         */
        void releaseAll() noexcept;

        /**
         * @brief Claims @p target for this set's driver.
         *
         * @param target The target the pass is about to draw into.
         * @return true when the driver holds the target now (first claim, or already this driver's); false when
         *         another driver holds it and the caller must skip its pass.
         */
        [[nodiscard]] bool claim(Target target);

        /** @brief Gives @p target back before the frame ends (a no-op when this set does not hold it). */
        void release(Target target) noexcept;

        /** @brief Gets how many targets this set holds. */
        std::size_t size() const noexcept;

        /** @brief Answers whether this set holds at least one target. */
        explicit operator bool() const noexcept;

      private:
        friend class TargetTable;

        Claims(TargetTable& table, FrameDriverId driver) noexcept;

        TargetTable*  table_{ nullptr };
        FrameDriverId driver_{ 0 };
        std::vector<Target> held_{};
    };

  public:
    /** @brief Builds an empty table: every target is free and nothing is built. */
    TargetTable() = default;

    /** @brief Drops the books; a live claim set must not outlive the table (see the class warning). */
    ~TargetTable();

    TargetTable(const TargetTable&)            = delete;
    TargetTable& operator=(const TargetTable&) = delete;

  public:
    /**
     * @brief Wires the table to the session it builds for.
     *
     * @details
     * - Called once per `Device::initialize()`, after the allocator is open and the device limits are known.
     * - Re-opening a table that still holds records is a wiring defect; `drain()` is how a session ends.
     *
     * @param device The Vulkan device, its entry points and the memory pool (borrowed).
     * @param limits The device facts a build compares against.
     * @param report Where a refusal is spoken (empty means "say nothing" - the tests' claim-only use).
     * @param park   Where a released record goes (empty means "destroy at release", for a table with no submission timeline).
     */
    void open(Device device, Limits limits, Report report, Park park);

    /** @brief Forgets the session: the device borrows and the claim books go (the records must be drained first). */
    void close() noexcept;

    /**
     * @brief Builds (or rebuilds) the Vulkan objects for @p target when they do not fit it, and answers the record.
     *
     * @details
     * - `planTarget` decides Reuse / ResizeInPlace / Rebuild; the borrow edge is compared as well, because a target
     *   that started or stopped borrowing has a different depth view to attach.
     * - ONE CALL, ONE ANSWER: the record is taken from the map under the SAME lock the build ran under, so a
     *   `release` on another thread cannot erase the entry between "the objects were built" and "here they are". A
     *   caller that asked for a boolean and then resolved it with `lookup` had that second call, and it answered null
     *   for exactly the release a host may announce mid-frame (R6: a release does not wait for the frames in flight).
     * - THE REPORT IS SPOKEN OUTSIDE THAT LOCK: a refusal is built under `map_mutex_` (where its episode lives) and
     *   handed to the sink after the lock is released, because a host diagnostic route may call back into the table
     *   (`peek` / `release`) or the device, and an observer called under the lock would deadlock that re-entry.
     * - A request this device cannot serve (a sample count it does not offer, a multisampled depth, a borrow from a
     *   target it has not built) is REFUSED with one warning naming the request and the limit, and nothing is
     *   created - the pass naming it is skipped, and `readColorImage` answers NotReady.
     *
     * @param target     The host's target (borrowed; its identity is the table's key).
     * @param lender_out Receives the strong lender share this call resolved (when @p target borrows), or null.
     *                   Kept by the claiming frame's `PassTarget` until the frame ends, so the park may destroy a
     *                   released lender only after no frame still attaches its image (``).
     * @return The record holding @p target's objects (shared, so a release announced right after this call parks it
     *         instead of destroying it), or null when the objects could not be built or do not fit the target.
     */
    [[nodiscard]] std::shared_ptr<TargetObjects> ensure(const vn::graphics::RenderTarget& target,
                                                        std::shared_ptr<TargetObjects>*    lender_out = nullptr);

    /**
     * @brief Finds the objects built for @p target.
     *
     * @param target The target's identity.
     * @return The record (shared, so a concurrent release's park keeps it alive), or null when it is not held.
     */
    std::shared_ptr<TargetObjects> lookup(Target target) const noexcept;

    /**
     * @brief Gets what the table has for @p target as a value taken under the map lock (see Peek).
     *
     * @details
     * - ONE SNAPSHOT, AND NO WAIT FOR FRAMES: the only wait this call can take is a BUILD in progress (a frame body
     *   holding the map lock inside `ensure`) - never for a frame to finish. A caller that needs the record itself
     *   may still borrow it with `lookup`; what it may not do is read that record's fields off the record path.
     * - A TARGET THE TABLE DOES NOT HOLD answers an unbuilt, fresh, empty value; the call never inserts an entry.
     *
     * @param target The target's identity.
     * @return The facts as of now (see Peek).
     */
    Peek peek(Target target) const;

    /**
     * @brief Removes @p target's entry and hands its record to the park.
     *
     * @details
     * - ONE VERB FOR BOTH HALVES: the entry leaves the map now (a later frame rebuilds it) and the images die once no
     *   frame that could still name them is in flight - which is the park's decision, not this table's. Without a park
     *   seam (a table with no submission timeline) the record is destroyed at once, so releasing never leaks its
     *   images, views or pool slices.
     *
     * @param target The target's identity.
     * @return true when the table held it, false when it was never built or already released.
     */
    [[nodiscard]] bool release(Target target);

    /**
     * @brief Takes every held record and clears the books (the session is ending).
     *
     * @details
     * - The CALLER destroys the records, in the order it wants (the device idles first, so the slices can go back to
     *   the pool). Claims are dropped here too: "the targets are gone" and "nobody holds them" are one fact.
     *
     * @return The records that were held, in no particular order.
     */
    [[nodiscard]] std::vector<std::shared_ptr<TargetObjects>> drain() noexcept;

    /**
     * @brief Starts one frame's claims for @p driver.
     *
     * @param driver The asking frame driver (see FrameDriverId).
     * @return The claim set; claims nothing until `Claims::claim` is called.
     */
    [[nodiscard]] Claims claim(FrameDriverId driver);

    /** @brief Gets which driver holds @p target, or nothing when it is free (a diagnostic view, not a reservation). */
    std::optional<FrameDriverId> holderOf(Target target) const;

    /** @brief Gets the claim books (see Numbers). */
    Numbers claimNumbers() const noexcept;

  private:
    friend class Claims;

    /**
     * @brief Builds or finds one target's record with the table's map lock already held (the body of @ref ensure).
     *
     * @details
     * - THE LOCKED HALF: it owns every map mutation and the build-refusal episodes, and it RETURNS the report rather
     *   than calling the sink - a host report route may call back into the table (`peek` / `release`), so the sink is
     *   invoked by @ref ensure after this call returned and the lock is released.
     *
     * @param target     The host target.
     * @param sink       The report callback copied under the lock (used only to decide whether a diagnostic is needed).
     * @param pending    Receives the diagnostic when a refusal reports.
     * @param lender_out Receives the strong lender share of a borrowed target (see @ref ensure), or null.
     * @return The record this call resolved or built, or null when refused.
     */
    std::shared_ptr<TargetObjects> ensureLocked(const vn::graphics::RenderTarget&              target,
                                                const Report&                                  sink,
                                                std::optional<vn::graphics::RenderDiagnostic>& pending,
                                                std::shared_ptr<TargetObjects>*                lender_out);


    bool   tryClaim(Target target, FrameDriverId driver) noexcept;
    void   releaseOne(Target target, FrameDriverId driver) noexcept;

  private:
    mutable std::mutex                                       map_mutex_{};
    std::unordered_map<Target, std::shared_ptr<TargetObjects>> targets_{};

    mutable std::mutex                                        claims_mutex_{};
    std::unordered_map<Target, FrameDriverId>                 holders_{};
    Numbers                                                   numbers_{};

    Device device_{};
    Limits limits_{};
    Report report_{};
    Park   park_{};
    /// The reusable wanted description `ensureLocked` fills (guarded by `map_mutex_`): its shape vectors keep their
    /// capacity across calls, so a steady frame resolves a target without building small vectors per pass.
    TargetDesc wanted_scratch_{};

    /**
     * @brief The build refusal causes, one episode each (see ReportEpisodes).
     *
     * @details
     * - ONE CAUSE PER CONDITION, NOT ONE FOR "the target was refused": each cause has a different repair, so sharing
     *   an episode would let the first refusal silence the next one.
     * - THE CAUSE ENUM IS THE TABLE: `episodes_` is sized and re-armed from this enum, so a new check adds its cause
     *   here and its episode is part of `rearmAll()` without a second list. A cause ends at the place its condition
     *   stops being true (`episodes_[BuildCause::...].rearm()`), while `rearmAll()` is the session boundary (`open`).
     */
    enum class BuildCause : std::uint8_t
    {
        SizeUnknown,       ///< A target with an unusable extent (0 in a dimension) was left unbuilt.
        Extent,            ///< A target's extent is above the device's target ceiling.
        Samples,           ///< A target asked for a sample count this device does not offer.
        SamplesDepth,      ///< A multisampled target declared its depth readable on a device without a depth resolve mode.
        BorrowSamples,     ///< A multisampled target tried to borrow its depth.
        BorrowSource,      ///< A borrower named a lender this device has not built (or one with no depth).
        BorrowUnreadable,  ///< A borrower named a lender whose multisampled depth has no single-sample picture.
        BorrowExtent,      ///< A borrower's extent differs from its lender's.
        BorrowSourceInUse, ///< A target another live target borrows its depth from tried to rebuild without its own depth picture.
        TooManyColors,     ///< A target asked for more colour attachments than the device (or the API) allows.
        ColorFormat,       ///< A target asked for a colour format this device cannot serve as a target.
        ResizeFailed,      ///< A target's attachments could not be rebuilt at a new extent.
        BuildFailed,       ///< A target's attachments could not be built (a created image/view failed).
        Count              ///< Not a cause: the number of causes.
    };

    ReportEpisodes<BuildCause> episodes_{};
};

VN_BACKEND_VK_NS_END

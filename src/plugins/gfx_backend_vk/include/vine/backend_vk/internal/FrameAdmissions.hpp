#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <memory>

#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentGeometry.hpp>
#include <vine/backend_vk/internal/ResidencyClaims.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief ONE FRAME'S RESIDENCY ADMISSIONS: the `Use` memo, the `Build` claims and the `Copy` temporaries, and what it
 *        BORROWS from the tables while it records.
 *
 * @details
 * - WHY THE FRAME OWNS THIS AND NOT THE CACHE. A claim is a promise that ends at a KNOWN point - the frame's
 *   completion evidence - so its owner must be the frame; a copy serves exactly one frame's commands and dies
 *   with it; and a BORROWED ENTRY is the entry the frame resolved, which a host may release while the frame is
 *   still recording (`R6`). Keeping all three here is what lets the recording path work from values and still hand
 *   everything back on every exit path (`G3`): the destructor WITHDRAWS what was not published, DISPOSES the copies
 *   and DROPS the borrows, so an abandoned frame leaves no key `Uploading` (`P1`), no bytes behind, and no entry
 *   the park has to keep waiting for.
 * - THE BORROW IS THE SECOND WINDOW OF A RELEASE (ADR-2026-11-24-residency-borrowing). A release erases the table's
 *   share and parks the objects behind `(the submission watermark, nobody still names the entry)`. `borrow` is how a
 *   frame says "I name this entry", so a `releaseContent` that lands mid-frame destroys nothing the recording frame
 *   is about to submit - and a frame that ends drops every share, which is what lets the park finally run.
 * - THREE ANSWERS, THREE LIFETIMES (see `ResidencyClaims::admit`). `Use` is remembered so the frame's later
 *   commands do not ask the table twice. `Build` is remembered AND its claim kept: `publishAll` publishes it when
 *   the frame completed, and a fill that FAILED never gets here - `ensureGeometry` lets the claim's own destructor
 *   return the key to `Absent`, so a refused fill can never publish itself. `Copy` is a detached entry this object
 *   owns for the rest of the frame. A REFUSED geometry (Build, Use repair or Copy) is remembered with its sentence
 *   in the same resolved-geometry memo, so `entryOf` answers null and `failureOf` answers the one reason for every
 *   later command of that head.
 * - IT HOLDS CLAIMS AND SHARES, NOT POINTERS INTO THE CACHE: a host may release a geometry while this frame is in
 *   flight (R6 allows it), which moves the entry out of the cache's table. A claim is self-contained (a table, a key
 *   and a token), and a borrowed entry is a `shared_ptr` (see @ref borrow), so publishing after such a release is a
 *   counted `stale` answer and reading the entry is safe - instead of a read of freed memory.
 * - A COPY IS FRAME SCRATCH AFTER IT IS BUILT. Its uploads are counted in `ContentGeometry::Progress::stream_builds`
 *   (they were really uploaded) and they ARE resident - they went into the stream table, so every later reader of them
 *   shares the copy - while the copy itself is not a cache entry and never appears under its key.
 * - IT HOLDS NO VULKAN OBJECT, ONLY BOOKS AND SHARES. A claim, a borrowed entry and a copy are all values whose
 *   destruction is enough, which is why its destructor takes no lock and cannot run client code (see the callback
 *   rule in `.github/copilot-instructions.md`).
 * - IT IS A TOP-LEVEL UNIT, NOT A NESTED CLASS OF `ContentCaches`: the frame driver owns one and reuses it across
 *   frames, while the cache only answers its questions. The resolved-geometry memo and the borrow set are reusable
 *   open-addressing indexes keyed by identity, so a frame with thousands of chunk placements pays one probe per
 *   lookup instead of a linear walk; the indexes keep their storage between frames, so a steady frame allocates
 *   nothing here.
 *
 * @warning NOT thread-safe and NOT shared: one frame driver creates it, on the thread that drives that frame.
 *          The table it talks to IS shared (its own lock), which is the point.
 *
 * @note Publish on the frame's COMPLETION EVIDENCE, not when the head returns: the design's rule 2 is "not before
 *       the fill is provably complete", and this backend's evidence today is the frame's waited fence (a warm-up
 *       publishes when its transfer-only submit returns). A frame that returns without reaching that point - a
 *       refused command buffer, a failed submit - must let the destructor withdraw instead.
 *
 * @see `.ai/design/graphics-sessions.md` §2.4, §3.1.4 (F4).
 */
class VN_BACKEND_VK_API FrameAdmissions final {
  public:
    /**
     * @brief What the two indexed lookups inspected over this object's lifetime (the cost-model witness).
     *
     * @details
     * - CUMULATIVE, so a caller takes the delta around a frame or a block of lookups. A linear memo would make the
     *   totals grow with the square of the resolved geometry count; an indexed one stays close to one probe per
     *   lookup (see `numbers`).
     */
    struct Numbers {
        std::uint64_t resolved_probes{ 0 }; ///< Slots inspected by the resolved-geometry memo.
        std::uint64_t borrow_probes{ 0 };   ///< Slots inspected by the borrow index.
    };

  public:
    /** @brief Builds a value that owns nothing and publishes nothing (a caller with no device). */
    FrameAdmissions() noexcept;

    /**
     * @brief Builds the admissions of one frame, asked in the name of @p session.
     *
     * @param session The frame driver's id (see `FrameDriverId`).
     */
    explicit FrameAdmissions(FrameDriverId session) noexcept;

    /** @brief Withdraws every unresolved claim and drops every copy (see the class note). */
    ~FrameAdmissions();

    /** @brief Takes over @p other's admissions; @p other is left empty. */
    FrameAdmissions(FrameAdmissions&& other) noexcept;

    /** @brief Settles what this object held, then takes over @p other's admissions. */
    FrameAdmissions& operator=(FrameAdmissions&& other) noexcept;

    FrameAdmissions(const FrameAdmissions&)            = delete;
    FrameAdmissions& operator=(const FrameAdmissions&) = delete;

  public:
    /**
     * @brief Opens this object for one frame's admissions, keeping the storage it already owns.
     *
     * @details
     * - The driver holds one `FrameAdmissions` and calls this per frame, so the resolved-geometry memo and the claim,
     *   copy and borrow lists keep their capacity: a steady frame allocates nothing here.
     * - Any unresolved admissions from an earlier call are withdrawn first (the same rule the destructor states).
     *
     * @param session The frame driver's id (see `FrameDriverId`).
     */
    void begin(FrameDriverId session) noexcept;

    /**
     * @brief Settles this frame: withdraws unresolved claims, drops frame-owned copies and releases its borrows.
     *
     * @details
     * - The arrays keep their capacity for the next `begin()`. The destructor calls this, so a frame that returns
     *   early through a guard leaves no key `Uploading` and no entry the park has to keep waiting for.
     */
    void clear() noexcept;

    /** @brief Gets the id this frame asks the residency table in (see `FrameDriverId`). */
    FrameDriverId session() const noexcept;

    /** @brief Gets what this frame already resolved for @p ref, or null (no second table ask). */
    ContentGeometry::GeometryEntry* entryOf(const vn::graphics::ContentRef& ref) const noexcept;

    /**
     * @brief Answers whether this frame has already resolved @p ref, as a use or a refusal.
     *
     * @details
     * - ONE PROBE FOR THE CALLER THAT ONLY WANTS TO SKIP A RESOLVED IDENTITY (the batch admission pass): asking
     *   `entryOf` and `failureOf` in turn would walk the memo twice for every already-known key.
     *
     * @param ref The identity to look up.
     * @return true when the memo already holds an answer (entry or refusal) for @p ref.
     */
    bool hasResolved(const vn::graphics::ContentRef& ref) const noexcept;

    /**
     * @brief Gets the refusal sentence this frame remembered for @p ref, or null when @p ref was not refused.
     *
     * @details
     * - A refused geometry is an answer of the frame head too: every later command of the same head receives the same
     *   sentence without asking the residency table or the cache again.
     *
     * @param ref The identity this frame may already have refused.
     * @return The stored sentence (valid until the next table insert or `clear`), or null when there is no refusal.
     */
    const vn::String* failureOf(const vn::graphics::ContentRef& ref) const noexcept;

    /** @brief Remembers a `Use` answer: @p entry is the cache's resident entry for @p ref. */
    void noteUsed(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry& entry);

    /** @brief Remembers a refused resolution for @p ref with the sentence later commands of this head receive. */
    void noteRefused(const vn::graphics::ContentRef& ref, const vn::String& why);

    /**
     * @brief Remembers a `Build` answer: @p claim settles at the frame's completion evidence (see the class note).
     *
     * @param claim The table's ticket (moved in).
     */
    void noteClaim(ResidencyClaims::Claim claim);

    /**
     * @brief Remembers a `Copy` answer: takes ownership of @p copy and answers the entry this frame uses.
     *
     * @param ref  The identity the copy was built for (the frame's later commands look it up by this).
     * @param copy The detached entry (its `source` names the shape; the frame's own value keeps it alive).
     * @return The entry this frame names; owned by this object until it is destroyed.
     */
    ContentGeometry::GeometryEntry* noteCopy(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry copy);

    /**
     * @brief Keeps @p entry alive until this frame ends: the frame resolved it, so a release may not destroy it.
     *
     * @details
     * - ONE SHARE PER ENTRY, NOT PER DRAW (`G10`): a frame that draws one geometry two hundred times takes one
     *   share, because the index deduplicates by the entry's address in O(1). It takes a type-erased
     *   `shared_ptr<const void>` because the four kinds of entry this backend retains have nothing in common but
     *   their lifetime - the frame never reads one through this list, it only keeps it.
     *
     * @param entry The entry to keep (empty is ignored).
     */
    void borrow(const std::shared_ptr<const void>& entry);

    /**
     * @brief Publishes every claim this frame holds: the fills they name are provably complete.
     *
     * @details
     * - EVERY CLAIM HERE NAMES A USABLE FILL: a build that failed never records one (its ticket returns the key to
     *   `Absent` where the failure happened), so publishing them all cannot make a broken entry `Resident`.
     * - A CLAIM WHOSE KEY A HOST RELEASED in the meantime answers `stale` instead - the documented, counted
     *   outcome, not an error (see `ResidencyClaims::Numbers::stale`).
     * - Idempotent: a published claim is empty, and the destructor's withdrawal of an empty claim does nothing.
     */
    void publishAll();

    /** @brief Gets the lookup probe totals (see @ref Numbers). */
    Numbers numbers() const noexcept;

  private:
    struct Impl;

    /// The frame driver whose residency this book answers for (see `FrameDriverId`).
    FrameDriverId session_{ 0 };
    /// The reusable per-frame books; created on the first admission so an empty object costs no allocation.
    std::unique_ptr<Impl> impl;
};

VN_BACKEND_VK_NS_END

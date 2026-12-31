#include <vine/backend_vk/internal/ContentGeometry.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/ContentAbi.hpp>
#include <vine/backend_vk/internal/ContentUploadBatches.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/EpochTable.hpp>
#include <vine/backend_vk/internal/FrameAdmissions.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>
#include <vine/graphics/Geometry.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::vertexFormatOf;

/**
 * @brief A dense open-addressed table from ContentRef to GeometryEntry, with tombstones for erasure.
 *
 * @details
 * - ONE FLAT VECTOR, so a lookup is a hash probe over contiguous slots rather than a node chase; growth rehashes at
 *   a 70% load (tombstones included) and erasure marks a tombstone (reclaimed on a later insert or same-size rehash).
 */
class GeometryTable final {
  public:
    using EntryPtr = std::shared_ptr<ContentGeometry::GeometryEntry>;

    struct Slot {
        vn::graphics::ContentRef key{};
        EntryPtr                 entry{};
        bool                     occupied{ false };
        bool                     tombstone{ false };
    };

    static constexpr std::size_t kInitialCapacity = 16U;

    EntryPtr* find(const vn::graphics::ContentRef& key) noexcept
    {
        if (slots_.empty()) {
            return nullptr;
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = hashOf(key) & mask;
        for (;;) {
            Slot& current = slots_[slot];
            if (current.occupied && current.key == key) {
                return &current.entry;
            }
            if (!current.occupied && !current.tombstone) {
                return nullptr;
            }
            slot = (slot + 1U) & mask;
        }
    }

    const EntryPtr* find(const vn::graphics::ContentRef& key) const noexcept
    {
        if (slots_.empty()) {
            return nullptr;
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = hashOf(key) & mask;
        for (;;) {
            const Slot& current = slots_[slot];
            if (current.occupied && current.key == key) {
                return &current.entry;
            }
            if (!current.occupied && !current.tombstone) {
                return nullptr;
            }
            slot = (slot + 1U) & mask;
        }
    }

    EntryPtr& insert(const vn::graphics::ContentRef& key, EntryPtr value)
    {
        if (slots_.empty()) {
            slots_.assign(kInitialCapacity, Slot{});
        }
        if ((count_ + tombstones_ + 1U) * 10U >= slots_.size() * 7U) {
            const bool grow = (count_ + 1U) * 10U >= slots_.size() * 4U;
            rehash(slots_.size() * (grow ? 2U : 1U));
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = hashOf(key) & mask;
        std::size_t       first_tombstone = std::numeric_limits<std::size_t>::max();
        for (;;) {
            Slot& current = slots_[slot];
            if (current.occupied && current.key == key) {
                current.entry = std::move(value);
                return current.entry;
            }
            if (current.tombstone && first_tombstone == std::numeric_limits<std::size_t>::max()) {
                first_tombstone = slot;
            }
            if (!current.occupied && !current.tombstone) {
                const std::size_t target = first_tombstone != std::numeric_limits<std::size_t>::max() ? first_tombstone : slot;
                Slot&             chosen = slots_[target];
                if (chosen.tombstone) {
                    --tombstones_;
                }
                chosen.key       = key;
                chosen.entry     = std::move(value);
                chosen.occupied  = true;
                chosen.tombstone = false;
                ++count_;
                return chosen.entry;
            }
            slot = (slot + 1U) & mask;
        }
    }

    bool erase(const vn::graphics::ContentRef& key) noexcept
    {
        if (slots_.empty()) {
            return false;
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       slot = hashOf(key) & mask;
        for (;;) {
            Slot& current = slots_[slot];
            if (current.occupied && current.key == key) {
                current.entry.reset();
                current.key       = vn::graphics::ContentRef{};
                current.occupied  = false;
                current.tombstone = true;
                --count_;
                ++tombstones_;
                return true;
            }
            if (!current.occupied && !current.tombstone) {
                return false;
            }
            slot = (slot + 1U) & mask;
        }
    }

    template <class Fn>
    void forEach(Fn&& fn) const
    {
        for (const Slot& slot : slots_) {
            if (slot.occupied) {
                fn(slot.key, slot.entry);
            }
        }
    }

    template <class Fn>
    void forEachMutable(Fn&& fn)
    {
        for (Slot& slot : slots_) {
            if (slot.occupied) {
                fn(slot.key, slot.entry);
            }
        }
    }

    void clear() noexcept
    {
        slots_.clear();
        count_      = 0U;
        tombstones_ = 0U;
    }

  private:
    static std::size_t hashOf(const vn::graphics::ContentRef& key) noexcept
    {
        std::size_t hash = key.id.bits() ^ (key.revision * 0x9E3779B97F4A7C15ULL);
        hash ^= hash >> 30U;
        hash *= 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 27U;
        hash *= 0x94d049bb133111ebULL;
        hash ^= hash >> 31U;
        return hash;
    }

    void rehash(const std::size_t capacity)
    {
        std::vector<Slot> next(capacity > kInitialCapacity ? capacity : kInitialCapacity);
        const std::size_t mask = next.size() - 1U;
        for (Slot& slot : slots_) {
            if (!slot.occupied) {
                continue;
            }
            std::size_t index = hashOf(slot.key) & mask;
            while (next[index].occupied) {
                index = (index + 1U) & mask;
            }
            next[index].occupied = true;
            next[index].key      = slot.key;
            next[index].entry    = std::move(slot.entry);
        }
        slots_      = std::move(next);
        tombstones_ = 0U;
    }

  private:
    std::vector<Slot> slots_{};
    std::size_t       count_{ 0U };
    std::size_t       tombstones_{ 0U };
};

} // namespace

struct ContentGeometry::Impl {
    const VolkDeviceTable* table{ nullptr };
    /// The table `residency()` / `progress()` answer before `create` (and after `destroy`).
    VolkDeviceTable empty_table{};
    VkDevice        device{ VK_NULL_HANDLE };
    /// The device's memory pool (borrowed: the device owns it and outlives this recorder).
    MemoryAllocator* allocator{ nullptr };

    /**
     * @brief THE UPLOADED BYTES: one entry per `(Buffer, revision)`, shared by every reader of them.
     *
     * @details
     * - STREAM MEMORY, UPLOADS, BATCHES AND RETIREMENT ARE `StreamCache`'S (`G1` / `G5`): this unit owns geometry
     *   revisions and their bindings, and asks the stream cache for the bytes they read. The cache reports every
     *   withdrawn upload through its observer (`clearBindings` below), so a geometry entry never pins a buffer after
     *   the bytes have left the cache.
     */
    StreamCache streams{};

    /// One entry per geometry IDENTITY (`ContentRef`: the geometry's id and the revision its shape was read at); the
    /// entry NAMES the description it was built from (a lease, see GeometryEntry / C8). Dense open-addressed table.
    GeometryTable geometries;

    /// Reusable batch-admission scratch: the missing descriptions by index and identity, plus the residency
    /// decisions, retaining capacity so a steady frame's merged batch allocates no per-frame vectors.
    std::vector<std::size_t>               batch_pending{};
    std::vector<vn::graphics::ContentRef>  batch_refs{};
    std::vector<ResidencyClaims::Decision> batch_decisions{};
    /// Shared uploads whose source liveness this admission call already confirmed: one `sourceIsStale` check per
    /// upload per scope instead of one per channel of every geometry reading it.
    detail::EpochTable<const StreamEntry*, std::uint8_t, detail::PointerHash> checked_uploads{};

    /** @brief Starts a stream-validity scope for one admission call. */
    void beginStreamCheck() noexcept
    {
        checked_uploads.clear();
    }

    /** @brief Whether @p upload's source is live at the bytes' revision, checking a shared upload once per scope. */
    bool streamCurrent(const StreamEntry* const upload) noexcept
    {
        if (upload == nullptr) {
            return false;
        }
        if (checked_uploads.find(upload) != nullptr) {
            return true;
        }
        if (upload->sourceIsStale()) {
            return false;
        }
        (void)checked_uploads.tryEmplace(upload, std::uint8_t{ 0 });
        return true;
    }

    /// @brief Whether @p upload is live and still names the bytes @p key identifies. */
    bool uploadMatches(const std::shared_ptr<const StreamEntry>& upload, const StreamKey& key) noexcept
    {
        return upload != nullptr && streamCurrent(upload.get()) && upload->key() == key;
    }

    /// Gives @p entry the lease of @p description, leaving the weak handle untouched when it already names it.
    static void adoptSource(GeometryEntry& entry, const vn::sptr<const vn::graphics::GeometryDescription>& description) noexcept
    {
        if (entry.source_address != description.get() || entry.source.expired()) {
            entry.source         = description;
            entry.source_address = description.get();
        }
    }

    /**
     * @brief WHO MAY BUILD a geometry: the device table two frame drivers share (F4, see `ResidencyClaims`).
     *
     * @details
     * - IT AGREES WITH @c geometries AT ALL TIMES: an entry exists there while its key is `Resident` (published), and
     *   a key leaves the table when its entry does (`releaseGeometry` forgets, `destroyAll` clears). The geometry table stays the
     *   TRUTH - a residency row that names a key this table does not hold is repaired, never trusted (see `ensureGeometry`).
     * - ITS OWN LOCK, SO THE ADMISSION DOES NOT NEED THIS CACHE'S: a competitor asks before it needs the tables. The
     *   order is always cache-lock-then-table-lock (see the class note).
     */
    ResidencyClaims residency;

    /**
     * @brief Re-points at a hole every binding naming one of @p withdrawn, by PUBLISHING a replacement entry.
     *
     * @details
     * - COPY-ON-WRITE, NEVER IN PLACE (see `GeometryEntry`): a frame of another driver records from the entry it resolved
     *   at its head, so a binding changes only by publishing a new entry and letting the old one live until every frame
     *   that named it has ended.
     * - ONE BODY FOR EVERY WITHDRAWAL (`G6`): the stream cache reports every entry about to leave (a release, a stale
     *   lookup, the frame-end sweep, an abandoned batch) through one observer call, and this method clears the bindings
     *   that name any of them in one pass over the geometry table.
     * - A CLEARED BINDING IS A HOLE, and `bindingsCurrent` is false for it, so the next frame that needs the bytes
     *   resolves - and uploads - them again (see `republish`).
     *
     * @param withdrawn The stream entries whose bindings become holes (may be empty).
     */
    void clearBindings(const std::span<const StreamEntry* const> withdrawn)
    {
        if (withdrawn.empty()) {
            return;
        }
        std::unordered_set<const StreamEntry*> quick;
        const bool                             use_quick = withdrawn.size() > 8U;
        if (use_quick) {
            quick.reserve(withdrawn.size() * 2U);
            for (const StreamEntry* entry : withdrawn) {
                (void)quick.insert(entry);
            }
        }
        const auto names = [&withdrawn, &quick, use_quick](const auto& binding) {
            const std::shared_ptr<const StreamEntry>& upload = binding.upload;
            if (upload == nullptr) {
                return false;
            }
            return use_quick ? quick.find(upload.get()) != quick.end()
                             : std::find(withdrawn.begin(), withdrawn.end(), upload.get()) != withdrawn.end();
        };
        geometries.forEachMutable([&](const vn::graphics::ContentRef&, std::shared_ptr<GeometryEntry>& entry) {
            const bool binds =
                std::any_of(entry->streams.begin(), entry->streams.end(), names) || std::any_of(entry->indices.begin(), entry->indices.end(), names);
            if (!binds) {
                return;
            }
            auto replacement = std::make_shared<GeometryEntry>(*entry);
            for (ChannelBinding& binding : replacement->streams) {
                if (names(binding)) {
                    binding = ChannelBinding{}; // a hole: the next frame that needs it uploads once (see fillStreams)
                }
            }
            for (IndexBinding& binding : replacement->indices) {
                if (names(binding)) {
                    binding = IndexBinding{}; // the same hole, on the index side
                }
            }
            entry = std::move(replacement);
        });
    }

    /// The stream uploads are made inside a geometry fill, and every one of them needs the same three things: the
    /// frame's command buffer (a device-local stream is copied on it), the driver's batch and the recording tally.
    struct StreamRecord {
        VkCommandBuffer commands{ VK_NULL_HANDLE }; ///< The frame's command buffer (passed to the stream cache).
        ContentBatchId  batch{ 0 };                 ///< The driver's upload batch (see ContentBatchId).
        BarrierTally*   tally{ nullptr };           ///< Receives the barriers the copies recorded, or null.
    };

    /**
     * @brief Gets (or uploads) one geometry revision's streams, ASKING THE RESIDENCY TABLE WHO MAY BUILD IT (F4).
     *
     * @details
     * - THREE ANSWERS, THREE FILLS (see `ResidencyClaims::admit`). `Use` returns the resident entry. `Build` fills the
     *   cache's entry and keeps the claim for the frame to publish. `Copy` fills a DETACHED entry the caller's frame
     *   owns and throws away - another driver is building this key, and waiting is the one shape in which two drivers
     *   can deadlock each other (`P2`).
     * - A REPEAT CALL PAYS NOTHING when every stream is resident, and repairs the HOLES a host release left: a
     *   release drops the buffer of the streams it named while the entry - and its other streams - stay, so the
     *   next frame uploads exactly what left (`RenderDevice::releaseContent(Buffer)`).
     * - A REFUSED BUILD IS REMEMBERED: an entry that could not be uploaded answers null from then on, so a broken
     *   geometry is reported once instead of failing the same way every frame. Its claim is NOT published - `Resident`
     *   has to mean "usable" - so the key returns to `Absent` and the next frame may claim it again (it then finds the
     *   remembered refusal and answers null without uploading).
     * - THE FRAME ASKS ONCE per description: `admissions` answers every later command of the same frame, so a frame with
     *   a thousand draws of one geometry costs one admission, not a thousand.
     *
     * @param description The geometry's shape as a value (the entry only NAMES it: see `GeometryEntry`).
     * @param admissions  This frame's admissions (see `FrameAdmissions`).
     * @param record      The frame's command buffer, batch and tally for every stream it uploads.
     * @param why         Receives the first failure's reason.
     * @return The entry this frame names (the cache's, or this frame's temporary copy), or null when a stream could not
     *         be uploaded.
     */
    GeometryEntry* ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                                FrameAdmissions&                                         admissions,
                                                const StreamRecord&                                      record,
                                                vn::String&                                              why)
    {
        const vn::graphics::ContentRef ref = description->ref();
        if (GeometryEntry* const known = admissions.entryOf(ref)) {
            return known;
        }
        if (const vn::String* const remembered = admissions.failureOf(ref)) {
            why = *remembered;
            return nullptr;
        }
        return resolveGeometryDecision(description, ref, residency.admit(ref, admissions.session()), admissions, record, why);
    }

    GeometryEntry* resolveGeometryDecision(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                           const vn::graphics::ContentRef&                         ref,
                                           ResidencyClaims::Decision                               decision,
                                           FrameAdmissions&                                       admissions,
                                           const StreamRecord&                                    record,
                                           vn::String&                                            why)
    {
        if (decision.kind == ResidencyClaims::Decision::Kind::Use) {
            std::shared_ptr<GeometryEntry>* const found = geometries.find(ref);
            if (found != nullptr && !(*found)->failed) {
                adoptSource(**found, description);
                if (!bindingsCurrent(**found, description) && republish(*found, description, record, why) == nullptr) {
                    (void)residency.forget(ref);
                    admissions.noteRefused(ref, why);
                    return nullptr;
                }
                admissions.noteUsed(ref, **found);
                admissions.borrow(*found);
                return found->get();
            }
            (void)residency.forget(ref);
            return ensureGeometry(description, admissions, record, why);
        }

        if (decision.kind == ResidencyClaims::Decision::Kind::Build) {
            std::shared_ptr<GeometryEntry>* const found = geometries.find(ref);
            if (found != nullptr && (*found)->failed) {
                why = (*found)->failure;
                admissions.noteRefused(ref, why);
                return nullptr;
            }
            std::shared_ptr<GeometryEntry>* slot = found;
            if (slot == nullptr) {
                slot = &geometries.insert(ref, std::make_shared<GeometryEntry>());
            }
            if (republish(*slot, description, record, why) == nullptr) {
                admissions.noteRefused(ref, why);
                return nullptr;
            }
            admissions.noteUsed(ref, **slot);
            admissions.borrow(*slot);
            admissions.noteClaim(std::move(decision.claim));
            return slot->get();
        }

        GeometryEntry copy = shapedFor(description);
        if (!fillStreams(copy, description, record, why)) {
            admissions.noteRefused(ref, why);
            return nullptr;
        }
        return admissions.noteCopy(ref, std::move(copy));
    }

    void ensureGeometryBatch(const std::span<const vn::sptr<const vn::graphics::GeometryDescription>> descriptions,
                             FrameAdmissions&                                                       admissions,
                             const StreamRecord&                                                    record)
    {
        batch_pending.clear();
        batch_refs.clear();
        for (std::size_t index = 0U; index < descriptions.size(); ++index) {
            const vn::sptr<const vn::graphics::GeometryDescription>& description = descriptions[index];
            if (description == nullptr) {
                continue;
            }
            const vn::graphics::ContentRef ref = description->ref();
            if (admissions.hasResolved(ref)) {
                continue;
            }
            batch_pending.push_back(index);
            batch_refs.push_back(ref);
        }
        if (batch_pending.empty()) {
            return;
        }
        residency.admitMany(batch_refs, admissions.session(), batch_decisions);
        vn::String why;
        for (std::size_t index = 0U; index < batch_pending.size(); ++index) {
            why.clear();
            (void)resolveGeometryDecision(descriptions[batch_pending[index]], batch_refs[index], std::move(batch_decisions[index]), admissions, record, why);
        }
    }

    /**
     * @brief Whether @p entry answers for @p description as it stands: false means the row must be re-resolved.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE KEY AND THE LEASE: every binding must name a LIVE upload of the bytes the description
     *   reads now - `(source, revision)`, the identity of one uploaded copy (`StreamKey`) - and the entry's lease must
     *   still name the buffer (a recycled address with the same revision number is a different object, see
     *   `StreamEntry::sourceIsStale`). A byte edit, an announced release (the binding was left a hole) and a hole whose
     *   buffer has moved on are all "not current", and nothing else is.
     * - IT DOES NOT COMPARE THE DECLARATION OR THE SHAPE, on purpose. A ref names ONE value: a host that reports an old
     *   revision again (`Geometry::setRevision`, the hazard the SDK warns about and cannot detect) describes that
     *   identity with another value, and every table in this backend then answers with the row the ref first named.
     *   Comparing the declaration here was tried and rejected (`vk-backend.md` 2.5, `D16`): it cannot cover the VALUE
     *   half (a program's text and a buffer's contents are compared nowhere), so it would answer one contract two ways,
     *   at one live read per binding per frame. The obligation is the SDK's to make impossible, not a table's to guess.
     * - THE BOUNDS ARE THE ONE THING IT CHECKS ITSELF: a description with more channel slots than the row holds cannot
     *   be indexed by it, so the answer is "resolve", never an out-of-range read.
     * - ONE CHECK PER UPLOAD PER ADMISSION SCOPE: `streamCurrent` memoizes a shared upload's liveness in
     *   `checked_uploads` for the call (`ensureGeometry` / `ensureGeometryBatch` start the scope), so a geometry reading
     *   one arena multiple times and several geometries sharing it pay one lease check.
     *
     * @param entry       The candidate entry.
     * @param description The shape the frame names.
     * @return true when every binding names the bytes this description reads right now.
     */
    bool bindingsCurrent(const GeometryEntry& entry, const vn::sptr<const vn::graphics::GeometryDescription>& description) noexcept
    {
        std::size_t slot = 0;
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            if (slot >= entry.streams.size()) {
                return false; // this description cannot be indexed by the row (see the note)
            }
            const ChannelBinding& binding = entry.streams[slot++];
            if (!uploadMatches(binding.upload, streamKeyOf(channel.channel.values.get()))) {
                return false;
            }
        }
        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        if (slot != entry.streams.size() || primitives.size() != entry.indices.size()) {
            return false; // the same bounds, counted on the other side
        }
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            const IndexBinding&                   binding = entry.indices[index];
            if (slice.empty()) {
                if (binding.upload != nullptr) {
                    return false; // the primitive stopped naming indices: its binding is a hole now
                }
                continue;
            }
            if (!uploadMatches(binding.upload, streamKeyOf(slice.values.get()))) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Re-resolves @p slot for @p description by PUBLISHING a replacement (see `GeometryEntry`).
     *
     * @details
     * - THE REPLACEMENT IS SHAPED FROM THE DESCRIPTION, never copied from the row it replaces (`G1`): the row's shape
     *   is the description's, and inheriting the old one is exactly what `bindingsCurrent` said is not current. It also
     *   re-states the lease for the LIVE value, so the frame-end sweep does not end a row this frame just used because
     *   the value that first built it ended.
     * - THE OLD ENTRY IS NOT MUTATED, IT IS DROPPED. A frame of another driver records from the entry it resolved at
     *   its head (`FrameAdmissions::borrow`), so replacing a binding in place would take away the share that keeps an
     *   upload alive under a command buffer that already names it. Publishing a new object leaves the old one - and
     *   every share it holds - to exactly the frames that borrowed it.
     * - NOTHING IS PARKED HERE, because a geometry entry owns no Vulkan object (see `withdrawGeometry`).
     *
     * @param slot        The table's share of the entry (replaced).
     * @param description The geometry's shape.
     * @param why         Receives the first failure's reason.
     * @return The entry this frame may use, or null when a stream could not be resolved (the slot is then a shaped,
     *         failed entry so the refusal is remembered rather than paid again).
     */
    GeometryEntry* republish(std::shared_ptr<GeometryEntry>&                          slot,
                             const vn::sptr<const vn::graphics::GeometryDescription>& description,
                             const StreamRecord&                                      record,
                             vn::String&                                              why)
    {
        auto replacement = std::make_shared<GeometryEntry>(shapedFor(description));
        if (!fillStreams(*replacement, description, record, why)) {
            return failGeometry(slot, description, why);
        }
        slot = std::move(replacement);
        return slot.get();
    }

    /**
     * @brief Builds one entry's SLOT SHAPE: a stream per non-empty channel (binding order) and a slot per primitive.
     *
     * @param description The geometry's shape.
     * @return The entry with every stream still missing (a null buffer) and its source leased.
     */
    static GeometryEntry shapedFor(const vn::sptr<const vn::graphics::GeometryDescription>& description)
    {
        GeometryEntry fresh;
        adoptSource(fresh, description);
        // One slot per NON-EMPTY channel, in channel order: that is the vertex-input binding order the pipeline
        // states, so a hole and its binding stay aligned.
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (!channel.channel.empty()) {
                fresh.streams.emplace_back();
            }
        }
        fresh.indices.resize(description->primitives().size());
        return fresh;
    }

    /**
     * @brief Resolves every binding of @p entry against the stream cache's uploads, building the ones whose bytes are absent.
     *
     * @details
     * - WHAT IS UPLOADED IS THE WHOLE BUFFER, once per `(source, revision)` (see `StreamCache::ensureStream`): two
     *   channels that slice one arena, and two geometries that read one buffer, share the copy. The SLICE is the
     *   reader's, so it lives on the binding (`ChannelBinding::offset`, `IndexBinding::first_index`).
     * - ONE OBSERVATION OF EACH SLICE: the length and the first element are read from the buffer the writer announced
     *   (`BufferSlice::resolvedLength`), never re-read after the copy - which is what keeps a concurrent append from
     *   moving the count between the read and the upload (`G10`).
     * - A CHANNEL WITH NO SCALARS IS A HOLE, not a failure: the segment covers nothing yet and a later revision fills it.
     *   A binding whose bytes CANNOT be uploaded is a failure, and `failGeometry` settles it.
     * - THE DRAW COUNT IS THE SMALLEST BINDING'S: a vertex index in range for one attribute and out of range for another
     *   is undefined behaviour, so the count names what every channel really holds.
     * - THE ENTRY IS ALREADY SHAPED FOR THIS DESCRIPTION, and that is a PRECONDITION, not something this function
     *   repairs: it fills slot N from channel N, so a row shaped for another shape is a caller's bug (`G4`). Every
     *   caller builds the row with `shapedFor` first - one shape source, and no second place that could disagree.
     *
     * @param entry       The entry to fill (its slot shape must already match @p description: see `shapedFor`).
     * @param description The geometry's shape.
     * @param record      The frame's command buffer, batch and tally for every stream it uploads.
     * @param why         Receives the first failure's reason.
     * @return true when every named binding is resolved.
     */
    bool fillStreams(GeometryEntry&                                           entry,
                                   const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                   const StreamRecord&                                      record,
                                   vn::String&                                              why)
    {
        std::size_t   slot     = 0;
        std::uint32_t smallest = std::numeric_limits<std::uint32_t>::max();
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            ChannelBinding&                       binding = entry.streams[slot++];
            const vn::graphics::AttributeChannel& source  = channel.channel;
            if (vertexFormatOf(source.components) == VK_FORMAT_UNDEFINED) {
                why = vn::String(u8"vk: an attribute channel states a component count Vulkan has no format for");
                return false;
            }
            const std::size_t length  = source.values != nullptr ? source.values->size() : 0U;
            const std::size_t scalars = vn::BufferSlice<float>::resolvedLength(length, source.offset, source.scalarCount);
            if (scalars == 0U) {
                binding = ChannelBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = streams.ensureStream(source.values, record.commands, record.batch, record.tally);
            if (upload == nullptr) {
                why = vn::String(u8"vk: a vertex channel's buffer could not be uploaded");
                return false;
            }
            binding = ChannelBinding{
                .upload       = upload,
                .offset       = upload->slice.offset + static_cast<std::uint64_t>(std::min(source.offset, length)) * sizeof(float),
                .vertex_count = static_cast<std::uint32_t>(std::min<std::size_t>(scalars / source.components, std::numeric_limits<std::uint32_t>::max())),
            };
            smallest = std::min(smallest, binding.vertex_count);
        }
        entry.vertex_count = smallest == std::numeric_limits<std::uint32_t>::max() ? 0U : smallest;

        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            IndexBinding&                         binding = entry.indices[index];
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            if (slice.empty()) {
                binding = IndexBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = streams.ensureStream(slice.values, record.commands, record.batch, record.tally);
            if (upload == nullptr) {
                why = vn::String(u8"vk: an index stream could not be uploaded");
                return false;
            }
            binding = IndexBinding{
                .upload      = upload,
                .offset      = upload->slice.offset,
                .first_index = static_cast<std::uint32_t>(std::min<std::size_t>(slice.begin(), std::numeric_limits<std::uint32_t>::max())),
                .count       = static_cast<std::uint32_t>(std::min<std::size_t>(slice.size(), std::numeric_limits<std::uint32_t>::max())),
            };
        }
        return true;
    }

    /**
     * @brief Marks one geometry entry refused: the cache keeps a broken SHAPED entry, so the refusal is not paid again.
     *
     * @details
     * - THE ENTRY IS REPLACED, NOT MUTATED. `bindingsCurrent` is false for a failed entry (every binding is a hole), so
     *   a replacement is what makes the next frame stop re-resolving it; and a frame that borrowed the old entry keeps
     *   exactly what it resolved (see `GeometryEntry`).
     * - NO OBJECT IS RELEASED HERE: the uploads the entry named are the stream cache's, and they stay resident - a
     *   build that failed on ONE channel must not throw away the bytes another geometry is already drawing with.
     * - THE REASON IS COPIED ONTO THE FAILED ENTRY (`G4` / `G11`): the entry remembers the same sentence so a later
     *   frame's lookup answers it instead of a generic one, while the caller keeps its own copy for this call.
     *
     * @param slot        The table's slot (replaced by a shaped, failed entry).
     * @param description The geometry's shape (what the replacement is shaped for).
     * @param why         The refusal sentence to remember (copied, not moved).
     * @return Always null, so a caller can write `return failGeometry(...)` with its `why` still populated.
     */
    GeometryEntry* failGeometry(std::shared_ptr<GeometryEntry>&                          slot,
                                const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                const vn::String&                                        why)
    {
        auto broken     = std::make_shared<GeometryEntry>(shapedFor(description));
        broken->failed  = true;
        broken->failure = why;
        slot            = std::move(broken);
        return nullptr;
    }

    /**
     * @brief Withdraws ONE geometry entry: the table's share leaves now, and the uploads it named are the stream
     *        cache's sweep business.
     *
     * @details
     * - TWO TRIGGERS, ONE BODY: the host's announcement (`ContentGeometry::releaseGeometry`) and the frame-end sweep
     *   that ends an entry whose SHAPE nobody but this cache names (`sweepUnheldGeometries`).
     * - THE CLAIM IS FORGOTTEN FIRST, so after the withdrawal the table agrees with this cache (F4): a claim still in
     *   flight over the key becomes STALE and cannot resurrect what nobody names any more (see
     *   `ResidencyClaims::forget`), and the next frame finds `Absent` instead of a key this geometry table does not hold.
     * - NOTHING IS PARKED, BECAUSE THIS ENTRY OWNS NO VULKAN OBJECT (`GeometryEntry`): it holds shares of uploads that
     *   live in their own table, so a frame that resolved it keeps exactly what it resolved, and the bytes leave only
     *   when the stream sweep finds them unheld - which can be this same frame end.
     *
     * @param entry The table iterator for the entry this withdraws (erased by this call).
     */
    void withdrawGeometry(const vn::graphics::ContentRef& key)
    {
        (void)residency.forget(key);
        (void)geometries.erase(key);
    }

    /**
     * @brief Ends every geometry entry whose SHAPE this cache is the last holder of.
     *
     * @details
     * - WHAT SAYS "NOBODY CAN ASK FOR THESE BYTES AGAIN": the description's own lease. A geometry holds the value for
     *   the revision it is ON (`Geometry::description()` caches exactly one), a frame that is still recording holds
     *   whatever its commands were built with, and a collection memo or a host-held command list holds whatever it may
     *   draw again - so when the value ends, nothing can ever name its key again. The row does NOT hold the value (see
     *   `GeometryEntry`), which is what makes the end observable at all.
     * - WHY THE TABLE HAS TO ASK. A SHAPE REVISION IS A NEW IDENTITY (`Geometry::bumpRevision` -> a new description),
     *   and `releaseContent(Geometry)` can only name the CURRENT one - the superseded description is unreachable from
     *   the host, so without this sweep every regeneration keeps one entry's streams for the session's life. The in-tree
     *   host that does this is `FpsOverlay::writePattern` (a fresh positions buffer plus `bumpRevision()` per published
     *   rate).
     * - WHAT IT DOES NOT COVER: culling or hiding. Those do not move the revision, so the geometry still holds its
     *   description and the entry stays - which is F27 / F28's promise (becoming visible again retransmits nothing).
     * - WHERE: a frame's end, once, BEFORE the stream sweep (`ContentCaches::endFrame`): dropping this entry drops its
     *   bindings, which is what lets an upload whose only reader left be collected in the same frame end. The cost is
     *   O(#resident entries) - one lease read per entry, never a walk over content rows (the criterion `I4` states).
     *
     * @return How many entries were withdrawn.
     */
    std::uint32_t sweepUnheldGeometries()
    {
        expired_geometries.clear();
        geometries.forEach([this](const vn::graphics::ContentRef& key, const std::shared_ptr<GeometryEntry>& entry) {
            if (entry->source.expired()) {
                expired_geometries.push_back(key);
            }
        });
        for (const vn::graphics::ContentRef& key : expired_geometries) {
            withdrawGeometry(key);
        }
        const std::uint32_t withdrawn = static_cast<std::uint32_t>(expired_geometries.size());
        expired_geometries.clear();
        return withdrawn;
    }

    std::vector<vn::graphics::ContentRef> expired_geometries{};

    /** @brief Forgets every geometry entry (the uploads it named are `streams`'). */
    void destroyGeometries() noexcept
    {
        geometries.clear();
    }

    /**
     * @brief Destroys every Vulkan object and blanks the books (the body of the public destroy, called with the lock).
     *
     * @details
     * - ONE IMPLEMENTATION, TWO CALLERS: `create` needs the same teardown at its start and on every failed step, and it
     *   already holds the lock - calling the public verb there would deadlock a non-recursive mutex.
     */
    void destroyAll() noexcept
    {
        // THE GEOMETRY ENTRIES GO BEFORE THE STREAM CACHE: they are the shares that could still keep an upload alive,
        // and clearing them first lets the cache tear down its buffers without a dangling binding table.
        destroyGeometries();
        streams.destroy();
        residency.clear();
        table     = nullptr;
        device    = VK_NULL_HANDLE;
        allocator = nullptr;
    }
};

ContentGeometry::ContentGeometry()
  : impl(std::make_unique<Impl>())
{}

ContentGeometry::~ContentGeometry()
{
    destroy();
}

bool ContentGeometry::create(const VolkDeviceTable& table,
                             const VkDevice device,
                             MemoryAllocator& allocator,
                             const DeviceFacts& facts,
                             const ContentLock::Lock& held)
{
    (void)held; // the type is the proof; an unheld lock cannot be built outside ContentLock (see `ContentLock`)
    impl->destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table     = &table;
    impl->device    = device;
    impl->allocator = &allocator;
    if (!impl->streams.create(table, device, allocator, facts)) {
        impl->destroyAll();
        return false;
    }
    // THE CACHE REPORTS EVERY WITHDRAWAL TO THE BINDING OWNER BEFORE ITS SHARE LEAVES: the observer removes the
    // geometry bindings that named the doomed uploads, so the parked VkBuffer's use_count can reach one (see
    // StreamCache::WithdrawObserver).
    impl->streams.setWithdrawObserver(
      [target = impl.get()](const std::span<const StreamEntry* const> withdrawn) { target->clearBindings(withdrawn); });
    return true;
}

void ContentGeometry::destroy() noexcept
{
    impl->destroyAll();
}

void ContentGeometry::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->streams.setRetirement(std::move(park));
}

ContentGeometry::GeometryEntry* ContentGeometry::ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description,
                                                                FrameAdmissions&                                         admissions,
                                                                const VkCommandBuffer                                    commands,
                                                                const ContentBatchId                                     batch,
                                                                vn::String&                                              why,
                                                                const ContentLock::Lock&                                 held,
                                                                BarrierTally* const                                      tally)
{
    (void)held;
    impl->beginStreamCheck();
    const Impl::StreamRecord record{ commands, batch, tally };
    return impl->ensureGeometry(description, admissions, record, why);
}

void ContentGeometry::ensureGeometryBatch(const std::span<const vn::sptr<const vn::graphics::GeometryDescription>> descriptions,
                                         FrameAdmissions&                                                       admissions,
                                         const VkCommandBuffer                                                  commands,
                                         const ContentBatchId                                                   batch,
                                         const ContentLock::Lock&                                               held,
                                         BarrierTally* const                                                    tally)
{
    (void)held;
    impl->beginStreamCheck();
    const Impl::StreamRecord record{ commands, batch, tally };
    impl->ensureGeometryBatch(descriptions, admissions, record);
}

std::shared_ptr<const ContentGeometry::StreamEntry> ContentGeometry::resolveInstanceStream(const vn::BufferSlice<float>& transforms,
                                                                                          const VkCommandBuffer         commands,
                                                                                          const ContentBatchId          batch,
                                                                                          vn::String&                   why,
                                                                                          const ContentLock::Lock&      held,
                                                                                          BarrierTally* const           tally)
{
    (void)held;
    return impl->streams.resolveInstanceStream(transforms, commands, batch, tally, why);
}

void ContentGeometry::batchCompleted(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->streams.batchCompleted(batch);
}

void ContentGeometry::batchAbandoned(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->streams.batchAbandoned(batch);
}

void ContentGeometry::batchRefused(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->streams.batchRefused(batch);
}

void ContentGeometry::batchUnproven(const ContentBatchId batch, const ContentLock::Lock& held, ContentUploadBatches& coordinator) noexcept
{
    (void)held;
    impl->streams.batchUnproven(batch, coordinator);
}

void ContentGeometry::closeBatch(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->streams.closeBatch(batch);
}

bool ContentGeometry::hasPendingUploads(const ContentBatchId batch, const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->streams.hasPendingUploads(batch);
}

void ContentGeometry::finishFrameHeadUploads(const VkCommandBuffer commands,
                                              const ContentBatchId batch,
                                              const ContentLock::Lock& held,
                                              BarrierTally* const tally) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    impl->streams.finishFrameHeadUploads(commands, batch, tally);
}

std::size_t ContentGeometry::releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description, const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || description == nullptr) {
        return 0;
    }
    // THE KEY IS THE VALUE'S OWN IDENTITY (`ref()`), read from the LIVE description the host named: the release answers
    // for what the object left, not for what it moved on to (see `cachedDescription()`, `D8`).
    const vn::graphics::ContentRef ref   = description->ref();
    const auto* const              found = impl->geometries.find(ref);
    if (found == nullptr) {
        // THE KEY IS FORGOTTEN EVEN WHEN NOTHING WAS RESIDENT (F4): after an announcement the table must agree with the
        // cache, or the next frame would find a key it may not claim. A claim still in flight over it becomes stale and
        // cannot resurrect what the host let go (see ResidencyClaims::forget).
        (void)impl->residency.forget(ref);
        return 0; // nothing was resident: already released
    }
    // A GEOMETRY RELEASE NAMES BYTES TOO (see `StreamCache::releaseBuffers`): the shape's channels and primitives ARE
    // the buffers this content reads, so the announcement takes those uploads away and every OTHER geometry that
    // shares them is re-pointed at a hole - which is what lets the residency row drop now and the next frame upload
    // exactly what left. A frame still recording keeps what it resolved (the replaced entries keep the shares).
    std::vector<const void*> named_buffers;
    named_buffers.reserve(description->channels().size() + description->primitives().size() * 2U);
    for (const vn::graphics::GeometryChannel& channel : description->channels()) {
        if (channel.channel.values != nullptr) {
            named_buffers.push_back(channel.channel.values.get());
        }
    }
    for (const vn::graphics::Primitive& primitive : description->primitives()) {
        if (primitive.indices.values != nullptr) {
            named_buffers.push_back(primitive.indices.values.get());
        }
        // A PRIMITIVE'S OWN INSTANCE SLICE IS ONE OF THE SHAPE'S BUFFERS (`Primitive::instance_transforms`; the engine
        // copies it onto each draw, see DrawListBake). A slice a DRAW carries instead is a draw argument and stays -
        // the division `vk-backend.md` 2.5 states for every upload, and the reason this loop names the shape and not
        // the commands a frame happened to record.
        if (primitive.instance_transforms.values != nullptr) {
            named_buffers.push_back(primitive.instance_transforms.values.get());
        }
    }
    (void)impl->streams.releaseBuffers(named_buffers);
    // THE ENTRY LEAVES LAST, so nothing this call did is undone by its own withdrawal.
    impl->withdrawGeometry(ref);
    return 1;
}

std::size_t ContentGeometry::releaseStreams(const void* buffer, const ContentLock::Lock& held)
{
    (void)held;
    // THE HOST NAMED BYTES: every upload of this buffer leaves, and every geometry that binds one is re-pointed at a
    // hole (see StreamCache::releaseBuffer). A frame still recording keeps what it resolved.
    return impl->streams.releaseBuffer(buffer);
}

std::uint32_t ContentGeometry::sweepUnheldGeometries(const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0;
    }
    // GEOMETRIES BEFORE STREAMS, because withdrawing a geometry entry drops the bindings that keep its uploads alive:
    // doing it in this order lets a stream whose only reader left be collected in THIS frame end (the report a host
    // reads after the frame then says what it means).
    const std::uint32_t withdrawn = impl->sweepUnheldGeometries();
    impl->streams.sweepUnheld();
    return withdrawn;
}

ContentGeometry::Progress ContentGeometry::progress(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->streams.progress();
}

ResidencyClaims& ContentGeometry::residency() noexcept
{
    return impl->residency;
}

const ResidencyClaims& ContentGeometry::residency() const noexcept
{
    return impl->residency;
}

VN_BACKEND_VK_NS_END

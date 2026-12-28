#include <vine/backend_vk/internal/FrameAdmissions.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief SplitMix64 finalizer: spreads sequential handles and aligned addresses across slot indices.
/// @param value Bits to mix.
/// @return The mixed bits.
std::size_t mixBits(std::uint64_t value) noexcept
{
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return static_cast<std::size_t>(value);
}

/// @brief Hashes a content identity for the frame memo.
/// @param ref The identity to hash.
/// @return The hash.
std::size_t hashRef(const vn::graphics::ContentRef& ref) noexcept
{
    return mixBits(ref.id.bits() ^ (ref.revision * 0x9E3779B97F4A7C15ULL));
}

/// @brief Hashes a borrowed entry address for the borrow set.
/// @param pointer The address to hash.
/// @return The hash.
std::size_t hashPointer(const void* pointer) noexcept
{
    return mixBits(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer)));
}

} // namespace

struct FrameAdmissions::Impl {
    /**
     * @brief One slot of the resolved-geometry memo (open addressing, linear probing).
     *
     * @details
     * - A STAMP NOT EQUAL TO THE CURRENT EPOCH IS EMPTY. Clearing increments the epoch, so the table's storage is
     *   reused without zeroing it; a live entry is a slot whose stamp equals the epoch and whose key matches.
     * - The value is a borrowed `GeometryEntry*`: the entry belongs to `ContentGeometry` or to this object's
     *   `copies`, both of which outlive the memo's use.
     */
    struct ResolvedSlot {
        vn::graphics::ContentRef              key{};
        ContentGeometry::GeometryEntry*       entry{ nullptr };
        std::uint64_t                         stamp{ 0 };
    };

    /// One slot of the borrow set; the key is the borrowed entry's address and the stamp is the current epoch.
    struct BorrowSlot {
        const void*   key{ nullptr };
        std::uint64_t stamp{ 0 };
    };

    /// The smallest table either index allocates; every capacity is a power of two.
    static constexpr std::size_t kMinSlots = 16U;

    std::vector<ResolvedSlot>                  resolved{};
    std::uint64_t                              resolved_epoch{ 1 };
    std::size_t                                resolved_live{ 0 };
    std::uint64_t                              resolved_probes{ 0 };
    std::vector<BorrowSlot>                    borrow_slots{};
    std::uint64_t                              borrow_epoch{ 1 };
    std::size_t                                borrow_live{ 0 };
    std::uint64_t                              borrow_probes{ 0 };
    /// The `Build` claims this frame holds: published at its completion evidence, withdrawn when that is never reached.
    std::vector<ResidencyClaims::Claim>        claimed{};
    /// The `Copy` temporaries this frame owns: detached entries no cache table holds (see noteCopy).
    std::vector<std::unique_ptr<ContentGeometry::GeometryEntry>> copies{};
    /// The entries this frame resolved and keeps alive until it ends (see borrow).
    std::vector<std::shared_ptr<const void>>   borrowed{};

    /// @brief Grows or rebuilds the memo's slot table, re-inserting only the current epoch's entries.
    /// @param capacity New power-of-two slot count.
    void rehashResolved(const std::size_t capacity)
    {
        std::vector<ResolvedSlot> replacement(capacity);
        if (!resolved.empty()) {
            const std::size_t mask = capacity - 1U;
            for (const ResolvedSlot& slot : resolved) {
                if (slot.stamp != resolved_epoch) {
                    continue;
                }
                std::size_t index = hashRef(slot.key) & mask;
                while (replacement[index].stamp == resolved_epoch) {
                    index = (index + 1U) & mask;
                }
                replacement[index] = slot;
            }
        }
        resolved = std::move(replacement);
    }

    /// @brief Grows or rebuilds the borrow slot table, re-inserting only the current epoch's entries.
    /// @param capacity New power-of-two slot count.
    void rehashBorrow(const std::size_t capacity)
    {
        std::vector<BorrowSlot> replacement(capacity);
        if (!borrow_slots.empty()) {
            const std::size_t mask = capacity - 1U;
            for (const BorrowSlot& slot : borrow_slots) {
                if (slot.stamp != borrow_epoch) {
                    continue;
                }
                std::size_t index = hashPointer(slot.key) & mask;
                while (replacement[index].stamp == borrow_epoch) {
                    index = (index + 1U) & mask;
                }
                replacement[index] = slot;
            }
        }
        borrow_slots = std::move(replacement);
    }

    /**
     * @brief Finds the entry remembered for @p ref in the current epoch.
     * @param ref The identity to look up.
     * @return The entry, or null when the memo has no current row for it.
     */
    ContentGeometry::GeometryEntry* findResolved(const vn::graphics::ContentRef& ref) noexcept
    {
        if (resolved.empty() || resolved_live == 0U) {
            return nullptr;
        }
        const std::size_t mask  = resolved.size() - 1U;
        std::size_t       index = hashRef(ref) & mask;
        for (;;) {
            const ResolvedSlot& slot = resolved[index];
            ++resolved_probes;
            if (slot.stamp != resolved_epoch) {
                return nullptr;
            }
            if (slot.key == ref) {
                return slot.entry;
            }
            index = (index + 1U) & mask;
        }
    }

    /**
     * @brief Stores or updates the entry remembered for @p ref in the current epoch.
     * @param ref   The identity to remember.
     * @param entry The entry it resolves to.
     */
    void setResolved(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry* const entry)
    {
        if (resolved.empty() || (resolved_live + 1U) * 10U > resolved.size() * 7U) {
            rehashResolved(resolved.empty() ? kMinSlots : resolved.size() * 2U);
        }
        const std::size_t mask  = resolved.size() - 1U;
        std::size_t       index = hashRef(ref) & mask;
        for (;;) {
            ResolvedSlot& slot = resolved[index];
            ++resolved_probes;
            if (slot.stamp != resolved_epoch) {
                slot = ResolvedSlot{ ref, entry, resolved_epoch };
                ++resolved_live;
                return;
            }
            if (slot.key == ref) {
                slot.entry = entry;
                return;
            }
            index = (index + 1U) & mask;
        }
    }

    /**
     * @brief Remembers @p entry in the borrow set, once per distinct address.
     * @param entry The share this frame names.
     */
    void insertBorrow(const std::shared_ptr<const void>& entry)
    {
        if (borrow_slots.empty() || (borrow_live + 1U) * 10U > borrow_slots.size() * 7U) {
            rehashBorrow(borrow_slots.empty() ? kMinSlots : borrow_slots.size() * 2U);
        }
        const void* const key   = entry.get();
        const std::size_t mask  = borrow_slots.size() - 1U;
        std::size_t       index = hashPointer(key) & mask;
        for (;;) {
            BorrowSlot& slot = borrow_slots[index];
            ++borrow_probes;
            if (slot.stamp != borrow_epoch) {
                break;
            }
            if (slot.key == key) {
                return;
            }
            index = (index + 1U) & mask;
        }
        borrowed.push_back(entry);
        borrow_slots[index] = BorrowSlot{ key, borrow_epoch };
        ++borrow_live;
    }

    /**
     * @brief Settles this frame's books while keeping every container's capacity for the next frame.
     */
    void clear() noexcept
    {
        // THE CLAIMS FIRST (their destructor puts an unresolved key back to Absent - P1's prevention, not its cleanup),
        // THEN THE COPIES - which own no Vulkan object, so dropping them is all there is to do (`ensureStream` put
        // their uploads in the cache's table) - AND THE BORROWS LAST, because they are what tells the park the frame
        // is over. The index tables keep their slots and capacity: advancing the epoch retires every row in O(1).
        claimed.clear();
        copies.clear();
        borrowed.clear();
        resolved_live = 0U;
        borrow_live   = 0U;
        ++resolved_epoch;
        if (resolved_epoch == 0U) {
            for (ResolvedSlot& slot : resolved) {
                slot.stamp = 0U;
            }
            resolved_epoch = 1U;
        }
        ++borrow_epoch;
        if (borrow_epoch == 0U) {
            for (BorrowSlot& slot : borrow_slots) {
                slot.stamp = 0U;
            }
            borrow_epoch = 1U;
        }
    }
};

FrameAdmissions::FrameAdmissions() noexcept = default;

FrameAdmissions::FrameAdmissions(const FrameDriverId session) noexcept
  : session_(session)
{}

FrameAdmissions::~FrameAdmissions()
{
    clear();
}

FrameAdmissions::FrameAdmissions(FrameAdmissions&& other) noexcept
  : session_(other.session_)
  , impl(std::move(other.impl))
{
    other.session_ = 0;
}

FrameAdmissions& FrameAdmissions::operator=(FrameAdmissions&& other) noexcept
{
    if (this != &other) {
        clear();
        session_ = other.session_;
        impl     = std::move(other.impl);
        other.session_ = 0;
    }
    return *this;
}

void FrameAdmissions::begin(const FrameDriverId session) noexcept
{
    clear();
    session_ = session;
}

void FrameAdmissions::clear() noexcept
{
    if (impl != nullptr) {
        impl->clear();
    }
}

FrameDriverId FrameAdmissions::session() const noexcept
{
    return session_;
}

ContentGeometry::GeometryEntry* FrameAdmissions::entryOf(const vn::graphics::ContentRef& ref) const noexcept
{
    return impl != nullptr ? impl->findResolved(ref) : nullptr;
}

void FrameAdmissions::noteUsed(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry& entry)
{
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    impl->setResolved(ref, &entry);
}

void FrameAdmissions::noteClaim(ResidencyClaims::Claim claim)
{
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    impl->claimed.push_back(std::move(claim));
}

void FrameAdmissions::borrow(const std::shared_ptr<const void>& entry)
{
    if (entry == nullptr) {
        return;
    }
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    impl->insertBorrow(entry);
}

ContentGeometry::GeometryEntry* FrameAdmissions::noteCopy(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry copy)
{
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    // THE COPY LIVES IN THIS OBJECT, NOT IN THE CACHE (see the class note): the cache's tables are keyed by identity,
    // and a second entry under one key would be a second thing every later frame could find.
    impl->copies.push_back(std::make_unique<ContentGeometry::GeometryEntry>(std::move(copy)));
    ContentGeometry::GeometryEntry* const stored = impl->copies.back().get();
    impl->setResolved(ref, stored);
    return stored;
}

void FrameAdmissions::publishAll()
{
    if (impl == nullptr) {
        return;
    }
    // EVERY CLAIM HERE NAMES A USABLE FILL: a failed build never records one (its ticket withdraws where the failure
    // happened). A claim whose key a host released in the meantime answers `stale` - counted, not an error.
    for (ResidencyClaims::Claim& claim : impl->claimed) {
        (void)claim.publish();
    }
}

FrameAdmissions::Numbers FrameAdmissions::numbers() const noexcept
{
    Numbers out;
    if (impl != nullptr) {
        out.resolved_probes = impl->resolved_probes;
        out.borrow_probes   = impl->borrow_probes;
    }
    return out;
}

VN_BACKEND_VK_NS_END

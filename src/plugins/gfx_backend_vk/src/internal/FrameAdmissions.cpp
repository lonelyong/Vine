#include <vine/backend_vk/internal/FrameAdmissions.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <vine/backend_vk/internal/EpochTable.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/// @brief Hashes a content identity for the frame memo.
struct RefHash {
    /// @brief Returns the mixed identity bits.
    /// @param ref The identity to hash.
    /// @return The slot hash.
    std::size_t operator()(const vn::graphics::ContentRef& ref) const noexcept
    {
        return detail::mixHash(ref.id.bits() ^ (ref.revision * 0x9E3779B97F4A7C15ULL));
    }
};

/// @brief Hashes a borrowed entry address for the borrow set.
struct PointerHash {
    /// @brief Returns the mixed address bits.
    /// @param pointer The address to hash.
    /// @return The slot hash.
    std::size_t operator()(const void* pointer) const noexcept
    {
        return detail::mixHash(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer)));
    }
};

/// @brief The empty value of the borrow set: membership is the only fact the frame needs to keep.
struct BorrowTag {};

/// @brief One resolved-geometry answer: the produced entry, or the refusal sentence when resolution failed.
struct GeometryAnswer {
    ContentGeometry::GeometryEntry* entry{ nullptr };
    vn::String                     failure{};
};

using ResolvedIndex = detail::EpochTable<vn::graphics::ContentRef, GeometryAnswer, RefHash>;
using BorrowIndex   = detail::EpochTable<const void*, BorrowTag, PointerHash>;

} // namespace

struct FrameAdmissions::Impl {
    /// The resolved-geometry `Use` memo: one row per identity the frame has already asked for.
    ResolvedIndex resolved{};
    /// The deduplicated borrowed entries, keyed by the entry's address (the share itself lives in `borrowed`).
    BorrowIndex borrow_keys{};
    /// The `Build` claims this frame holds: published at its completion evidence, withdrawn when that is never reached.
    std::vector<ResidencyClaims::Claim> claimed{};
    /// The `Copy` temporaries this frame owns: detached entries no cache table holds (see noteCopy).
    std::vector<std::unique_ptr<ContentGeometry::GeometryEntry>> copies{};
    /// The entries this frame resolved and keeps alive until it ends (see borrow).
    std::vector<std::shared_ptr<const void>> borrowed{};

    /**
     * @brief Settles this frame's books while keeping every container's capacity for the next frame.
     */
    void clear() noexcept
    {
        // THE CLAIMS FIRST (their destructor puts an unresolved key back to Absent - P1's prevention, not its cleanup),
        // THEN THE COPIES - which own no Vulkan object, so dropping them is all there is to do (`ensureStream` put
        // their uploads in the cache's table) - AND THE BORROWS LAST, because they are what tells the park the frame
        // is over. The indexes retire their rows by epoch and keep their storage: clearing is O(1), not a walk.
        claimed.clear();
        copies.clear();
        borrowed.clear();
        resolved.clear();
        borrow_keys.clear();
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
    if (impl == nullptr) {
        return nullptr;
    }
    const GeometryAnswer* const answer = impl->resolved.find(ref);
    return answer != nullptr ? answer->entry : nullptr;
}

const vn::String* FrameAdmissions::failureOf(const vn::graphics::ContentRef& ref) const noexcept
{
    if (impl == nullptr) {
        return nullptr;
    }
    const GeometryAnswer* const answer = impl->resolved.find(ref);
    return answer != nullptr && answer->entry == nullptr ? &answer->failure : nullptr;
}

void FrameAdmissions::noteUsed(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry& entry)
{
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    GeometryAnswer answer;
    answer.entry = &entry;
    impl->resolved.insertOrAssign(ref, std::move(answer));
}

void FrameAdmissions::noteRefused(const vn::graphics::ContentRef& ref, const vn::String& why)
{
    if (impl == nullptr) {
        impl = std::make_unique<Impl>();
    }
    GeometryAnswer answer;
    answer.failure = why;
    impl->resolved.insertOrAssign(ref, std::move(answer));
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
    const void* const key = entry.get();
    if (impl->borrow_keys.find(key) != nullptr) {
        return;
    }
    // THE SHARE GOES IN BEFORE THE ROW: if inserting the row fails, the frame has dropped no share it may need for a
    // command it already recorded, and the next frame clears both.
    impl->borrowed.push_back(entry);
    (void)impl->borrow_keys.tryEmplace(key, BorrowTag{});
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
    GeometryAnswer                         answer;
    answer.entry = stored;
    impl->resolved.insertOrAssign(ref, std::move(answer));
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
        out.resolved_probes = impl->resolved.probes();
        out.borrow_probes   = impl->borrow_keys.probes();
    }
    return out;
}

VN_BACKEND_VK_NS_END

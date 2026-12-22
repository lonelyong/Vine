#include <vine/backend_vk/internal/FrameAdmissions.hpp>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

VN_BACKEND_VK_NS_BEGIN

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
  , resolved_(std::move(other.resolved_))
  , claimed_(std::move(other.claimed_))
  , copies_(std::move(other.copies_))
  , borrowed_(std::move(other.borrowed_))
{}

FrameAdmissions& FrameAdmissions::operator=(FrameAdmissions&& other) noexcept
{
    if (this != &other) {
        clear();
        session_  = other.session_;
        resolved_ = std::move(other.resolved_);
        claimed_  = std::move(other.claimed_);
        copies_   = std::move(other.copies_);
        borrowed_ = std::move(other.borrowed_);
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
    // THE CLAIMS FIRST (their destructor puts an unresolved key back to Absent - P1's prevention, not its cleanup),
    // THEN THE COPIES - which own no Vulkan object, so dropping them is all there is to do (`ensureStream` put their
    // uploads in the cache's table) - AND THE BORROWS LAST, because they are what tells the park the frame is over.
    // The containers keep their capacity so the driver's reusable book allocates nothing on a steady frame.
    claimed_.clear();
    copies_.clear();
    resolved_.clear();
    borrowed_.clear();
}

FrameDriverId FrameAdmissions::session() const noexcept
{
    return session_;
}

ContentGeometry::GeometryEntry* FrameAdmissions::entryOf(const vn::graphics::ContentRef& ref) const noexcept
{
    for (const auto& [known_ref, entry] : resolved_) {
        if (known_ref == ref) {
            return entry;
        }
    }
    return nullptr;
}

void FrameAdmissions::noteUsed(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry& entry)
{
    for (auto& [known_ref, known_entry] : resolved_) {
        if (known_ref == ref) {
            known_entry = &entry;
            return;
        }
    }
    resolved_.emplace_back(ref, &entry);
}

void FrameAdmissions::noteClaim(ResidencyClaims::Claim claim)
{
    claimed_.push_back(std::move(claim));
}

void FrameAdmissions::borrow(const std::shared_ptr<const void>& entry)
{
    if (entry == nullptr) {
        return;
    }
    // DEDUPLICATED BY ADDRESS: a frame that resolves one geometry two hundred times takes ONE share (see the header),
    // and the list is short because it holds distinct entries, not draws.
    const auto known =
        std::find_if(borrowed_.begin(), borrowed_.end(), [&entry](const std::shared_ptr<const void>& held) { return held.get() == entry.get(); });
    if (known == borrowed_.end()) {
        borrowed_.push_back(entry);
    }
}

ContentGeometry::GeometryEntry* FrameAdmissions::noteCopy(const vn::graphics::ContentRef& ref, ContentGeometry::GeometryEntry copy)
{
    // THE COPY LIVES IN THIS OBJECT, NOT IN THE CACHE (see the class note): the cache's tables are keyed by identity,
    // and a second entry under one key would be a second thing every later frame could find.
    copies_.push_back(std::make_unique<ContentGeometry::GeometryEntry>(std::move(copy)));
    ContentGeometry::GeometryEntry* const stored = copies_.back().get();
    for (auto& [known_ref, known_entry] : resolved_) {
        if (known_ref == ref) {
            known_entry = stored;
            return stored;
        }
    }
    resolved_.emplace_back(ref, stored);
    return stored;
}

void FrameAdmissions::publishAll()
{
    // EVERY CLAIM HERE NAMES A USABLE FILL: a failed build never records one (its ticket withdraws where the failure
    // happened). A claim whose key a host released in the meantime answers `stale` - counted, not an error.
    for (ResidencyClaims::Claim& claim : claimed_) {
        (void)claim.publish();
    }
}

VN_BACKEND_VK_NS_END

#include <vine/backend_vk/internal/ContentUploadBatches.hpp>

#include <new>
#include <utility>

VN_BACKEND_VK_NS_BEGIN

ContentBatchHandle::ContentBatchHandle(ContentBatchHandle&& other) noexcept
  : owner_(std::exchange(other.owner_, nullptr))
  , id_(std::exchange(other.id_, 0U))
  , lifetime_(std::move(other.lifetime_))
{
    other.lifetime_.reset();
}

ContentBatchHandle& ContentBatchHandle::operator=(ContentBatchHandle&& other) noexcept
{
    if (this != &other) {
        closeIfAlive();
        owner_    = std::exchange(other.owner_, nullptr);
        id_       = std::exchange(other.id_, 0U);
        lifetime_ = std::move(other.lifetime_);
        other.lifetime_.reset();
    }
    return *this;
}

ContentBatchHandle::~ContentBatchHandle()
{
    closeIfAlive();
}

void ContentBatchHandle::closeIfAlive() noexcept
{
    if (owner_ == nullptr || id_ == 0U) {
        return;
    }
    if (const std::shared_ptr<const void> alive = lifetime_.lock(); alive != nullptr) {
        owner_->closeFromHandle(id_);
    }
}

ContentUploadBatches::ContentUploadBatches(ContentLock& lock)
  : lock_(lock)
{
}

ContentUploadBatches::~ContentUploadBatches()
{
    destroy();
}

void ContentUploadBatches::setParticipants(Participants participants)
{
    participants_ = std::move(participants);
}

ContentBatchHandle ContentUploadBatches::open() noexcept
{
    const ContentBatchId id = next_++;
    try {
        open_.insert(id);
    }
    catch (const std::bad_alloc&) {
        // The verb is no-throw (see the header): a host allocation failure answers "no batch opened" instead of
        // terminating, and the caller refuses its scratch without leaving a partial batch in the table.
        return ContentBatchHandle{};
    }
    return ContentBatchHandle(this, id, lifetime_token_);
}

void ContentUploadBatches::finish(const ContentBatchId batch, const ContentBatchVerdict verdict, const ContentLock::Lock& held) noexcept
{
    if (batch == 0U || open_.find(batch) == open_.end()) {
        return;
    }
    if (participants_.finish) {
        participants_.finish(batch, verdict, held, *this);
    }
}

void ContentUploadBatches::abandon(const ContentBatchId batch, const ContentLock::Lock& held) noexcept
{
    if (batch == 0U || open_.find(batch) == open_.end()) {
        return;
    }
    if (participants_.abandon) {
        participants_.abandon(batch, held);
    }
}

bool ContentUploadBatches::hasPending(const ContentBatchId batch, const ContentLock::Lock& held) const noexcept
{
    if (batch == 0U || open_.find(batch) == open_.end()) {
        return false;
    }
    return participants_.has_pending ? participants_.has_pending(batch, held) : false;
}

void ContentUploadBatches::quarantine(std::function<void()> release)
{
    if (release) {
        quarantine_.push_back(std::move(release));
    }
}

void ContentUploadBatches::closeFromHandle(const ContentBatchId batch) noexcept
{
    if (batch == 0U) {
        return;
    }
    const ContentLock::Lock held = lock_.lock();
    if (open_.find(batch) == open_.end()) {
        return;
    }
    if (participants_.close) {
        participants_.close(batch, held);
    }
    open_.erase(batch);
}

void ContentUploadBatches::destroy() noexcept
{
    for (auto& release : quarantine_) {
        if (release) {
            release();
        }
    }
    quarantine_.clear();
    open_.clear();
}

void ContentUploadBatches::destroy(const ContentLock::Lock& held) noexcept
{
    while (!open_.empty()) {
        const ContentBatchId batch = *open_.begin();
        // Closed while its row is still open, matching closeFromHandle: the participant's close runs before the
        // batch leaves the coordinator's table, and only then is the row erased.
        if (participants_.close) {
            participants_.close(batch, held);
        }
        open_.erase(batch);
    }
    destroy();
}

VN_BACKEND_VK_NS_END

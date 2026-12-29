#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <unordered_set>
#include <vector>

#include <vine/backend_vk/internal/ContentBatch.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief What one upload batch's submission proved (F8 / N10).
 *
 * @details
 * - `Completed`: the queue accepted the submit and its fence proved completion; staging returns to reuse.
 * - `Refused`: the queue admitted nothing; the command buffer never ran, so staging is safe to destroy/reuse.
 * - `Unproven`: the queue accepted the submit but its fence wait did not prove completion; staging may still be read
 *   by the GPU and is quarantined under the coordinator/device beyond driver teardown.
 */
enum class ContentBatchVerdict : std::uint8_t
{
    Completed,
    Refused,
    Unproven,
};

class ContentUploadBatches;

/**
 * @brief A move-only handle for one driver's upload batch (see `ContentUploadBatches`).
 *
 * @details
 * - Destruction closes the batch and abandons any pending work that was never submitted; `close` is idempotent.
 * - The handle observes the coordinator's lifetime through a weak token rather than assuming destruction order:
 *   once the coordinator is gone the handle becomes empty (`valid()` is false) and its later destruction touches no
 *   freed state. A handle and its coordinator still must not be destroyed concurrently on two threads.
 */
class ContentBatchHandle final {
  public:
    ContentBatchHandle() noexcept = default;
    ContentBatchHandle(const ContentBatchHandle&)            = delete;
    ContentBatchHandle& operator=(const ContentBatchHandle&) = delete;
    ContentBatchHandle(ContentBatchHandle&& other) noexcept;
    ContentBatchHandle& operator=(ContentBatchHandle&& other) noexcept;
    ~ContentBatchHandle();

  public:
    /** @brief Gets the batch id, or 0 when this handle is empty/closed or its coordinator is gone. */
    ContentBatchId id() const noexcept
    {
        return valid() ? id_ : 0U;
    }

    /** @brief Answers whether this handle owns a live batch of a still-living coordinator. */
    bool valid() const noexcept
    {
        return owner_ != nullptr && id_ != 0U && !lifetime_.expired();
    }

  private:
    friend class ContentUploadBatches;
    ContentBatchHandle(ContentUploadBatches* owner, ContentBatchId id, std::weak_ptr<const void> lifetime) noexcept
      : owner_(owner)
      , id_(id)
      , lifetime_(std::move(lifetime))
    {
    }

    /// Closes the owned batch when the coordinator's lifetime token is still alive; a no-op after coordinator teardown.
    void closeIfAlive() noexcept;

    ContentUploadBatches*     owner_{ nullptr };
    ContentBatchId            id_{ 0 };
    /// Weak observation of the coordinator's lifetime token; empty when the owner has been destroyed.
    std::weak_ptr<const void> lifetime_{};
};

/**
 * @brief The sole owner of `ContentBatchId` minting and each driver's upload-batch lifecycle (F8 / N10).
 *
 * @details
 * - Participants (`ContentImages`, `ContentGeometry`/`StreamCache`) keep their own pending entries, staging books and
 *   publication rules; this coordinator only mints ids, holds the open-batch table, fans one verdict out to every
 *   participant exactly once, and owns `Unproven` staging quarantined beyond driver teardown.
 * - `ContentCaches` owns this object and the one `ContentLock`; `finish`/`abandon`/`hasPending` receive the caller's
 *   lock proof, while the handle's destructor reaches `closeFromHandle`, which takes that same lock once. Each handle
 *   holds a weak token of this coordinator, so destroying the coordinator first leaves the handle inert instead of
 *   dangling.
 */
class VN_BACKEND_VK_API ContentUploadBatches final {
  public:
    struct Participants {
        using Finish = std::function<void(ContentBatchId, ContentBatchVerdict, const ContentLock::Lock&, ContentUploadBatches&)>;
        using Abandon = std::function<void(ContentBatchId, const ContentLock::Lock&)>;
        using Close = std::function<void(ContentBatchId, const ContentLock::Lock&)>;
        using HasPending = std::function<bool(ContentBatchId, const ContentLock::Lock&)>;

        Finish     finish{};
        Abandon    abandon{};
        Close      close{};
        HasPending has_pending{};
    };

  public:
    explicit ContentUploadBatches(ContentLock& lock);
    ~ContentUploadBatches();

    ContentUploadBatches(const ContentUploadBatches&)            = delete;
    ContentUploadBatches& operator=(const ContentUploadBatches&) = delete;

  public:
    /** @brief Registers the upload participants (call before opening batches). */
    void setParticipants(Participants participants);

    /**
     * @brief Mints a new batch id and returns its owning RAII handle (called under the content lock).
     *
     * @details
     * - A host allocation failure while recording the batch returns an EMPTY handle (`valid() == false`) rather
     *   than throwing from this no-throw verb: the caller sees "no batch could be opened" and refuses its scratch.
     * - The id is never reused, even for a failed open.
     *
     * @return The handle, or an empty one when the open table could not record the batch.
     */
    [[nodiscard]] ContentBatchHandle open() noexcept;

    /** @brief Fans one verdict out to every participant and owns any `Unproven` cleanup handed to quarantine. */
    void finish(ContentBatchId batch, ContentBatchVerdict verdict, const ContentLock::Lock& held) noexcept;

    /** @brief Pre-submit abandon path for the batch (the command buffer was never submitted). */
    void abandon(ContentBatchId batch, const ContentLock::Lock& held) noexcept;

    /** @brief Takes ownership of staging cleanup that must survive driver/scratch teardown until device teardown. */
    void quarantine(std::function<void()> release);

    /** @brief Answers whether any participant still has pending upload work for @p batch. */
    bool hasPending(ContentBatchId batch, const ContentLock::Lock& held) const noexcept;

    /** @brief Releases all quarantined staging cleanup and forgets open batches (device teardown). */
    void destroy() noexcept;

    /**
     * @brief Closes every still-open batch under @p held before releasing quarantined staging cleanup.
     *
     * @details
     * - A handle that outlived its driver but is destroyed before its coordinator lets teardown close the participant
     *   books here rather than leaving them behind in two units; the plain @ref destroy is the destructor fallback
     *   and never invokes participants (they may already be gone).
     *
     * @param held The content lock proof (the caller holds the caches' lock).
     */
    void destroy(const ContentLock::Lock& held) noexcept;

  private:
    friend class ContentBatchHandle;

    void closeFromHandle(ContentBatchId batch) noexcept;

    ContentLock&                        lock_;
    /// Shared only with this coordinator and its handles; a handle's weak view expires with the coordinator.
    std::shared_ptr<const void>         lifetime_token_{ std::make_shared<const int>(0) };
    Participants                        participants_{};
    ContentBatchId                      next_{ 1U };
    std::unordered_set<ContentBatchId>  open_{};
    std::vector<std::function<void()>>  quarantine_{};
};

VN_BACKEND_VK_NS_END

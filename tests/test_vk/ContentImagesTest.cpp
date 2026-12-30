/**
 * @brief The image cache's lookup tables: samplers are keyed by value in a hash table, and a batch's pending uploads
 *        are keyed by texture identity.
 *
 * WHY THIS FILE EXISTS. `samplerFor` runs for every textured slot and for the shadow sampler at every frame head, and
 * a session may hold up to the device's `maxSamplerAllocationCount` (the spec's floor is 4000) distinct states; a
 * linear walk over the sampler vector made that cost grow with the session. The per-batch pending list had the same
 * shape: a frame uploading many textures walked every earlier pending entry for each new one. Both are hash tables
 * now, and these cases pin the equal-state reuse, the hash's zero normalization and the pending/published
 * bookkeeping.
 */

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/Sampler.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>

using vn::sptr;
using vn::String;
using vn::backend_vk::ContentImages;
using vn::backend_vk::ContentLock;
using vn::backend_vk::Device;
using vn::backend_vk::Handles;
using vn::backend_vk::MemoryAllocator;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::RenderBackend;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::Sampler;
using vn::graphics::Texture2D;

namespace
{

/**
 * @brief Mints a batch id for this standalone cache test; production ids come from `ContentUploadBatches`.
 *
 * @return A fresh non-zero batch id.
 */
ContentImages::BatchId nextBatchId() noexcept
{
    static ContentImages::BatchId next = 1U;
    return next++;
}

/**
 * @brief The real device an image cache needs: an allocator over its pool and a command pool to record into.
 */
struct ImagesDevice {
    sptr<RenderBackend> backend;
    Handles             handles{};
    VolkDeviceTable     table{};
    MemoryAllocator     allocator;
    vn::backend_vk::DeviceFacts facts{};
    vn::backend_vk::ResourceTokens tokens;
    VkCommandPool       pool{ VK_NULL_HANDLE };
    bool                ready{ false };

    ImagesDevice()
    {
        backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
        if (backend == nullptr || !backend->initialize()) {
            return;
        }
        auto* const device = dynamic_cast<Device*>(backend.get());
        if (device == nullptr) {
            return;
        }
        handles = device->handles();
        if (handles.device == VK_NULL_HANDLE || handles.physical == VK_NULL_HANDLE) {
            return;
        }
        volkLoadDeviceTable(&table, handles.device);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(handles.physical, &memory);
        if (!allocator.open(table, handles.device, memory, 0U, 0U, 1U)) {
            return;
        }
        facts.max_anisotropy = 16.0F;
        facts.max_sampler_lod_bias = 2.0F;
        facts.max_sampler_count = 4000U;
        facts.max_texture_extent = 16384U;
        vn::backend_vk::fillDeviceFormatFacts(handles.physical, facts);
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.queueFamilyIndex = handles.graphics_family;
        if (table.vkCreateCommandPool(handles.device, &pool_info, nullptr, &pool) != VK_SUCCESS) {
            pool = VK_NULL_HANDLE;
            return;
        }
        ready = true;
    }

    ~ImagesDevice()
    {
        if (pool != VK_NULL_HANDLE && handles.device != VK_NULL_HANDLE) {
            table.vkDestroyCommandPool(handles.device, pool, nullptr);
        }
        allocator.close();
        if (backend != nullptr) {
            backend->shutdown();
        }
    }

    /** @brief Allocates and begins one primary command buffer from @ref pool, or null on failure. */
    VkCommandBuffer beginCommand() const
    {
        VkCommandBufferAllocateInfo allocate{};
        allocate.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool        = pool;
        allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1U;
        VkCommandBuffer commands    = VK_NULL_HANDLE;
        if (table.vkAllocateCommandBuffers(handles.device, &allocate, &commands) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (table.vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return commands;
    }

    void endCommand(const VkCommandBuffer commands) const
    {
        (void)table.vkEndCommandBuffer(commands);
    }
};

/** @brief A complete 1x1 RGBA8 texture with one white texel. */
[[nodiscard]] sptr<Texture2D> makeTexture()
{
    auto image = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel = image->mipData(0);
    texel[0] = std::byte{ 255U };
    texel[1] = std::byte{ 255U };
    texel[2] = std::byte{ 255U };
    texel[3] = std::byte{ 255U };
    auto texture = vn::make_shared<Texture2D>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    texture->setImage(image);
    return texture;
}

} // namespace

TEST(VkContentImagesTest, SamplerCacheReusesEqualStatesAndRefusesInvalidOnes)
{
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const Sampler base  = Sampler{};
    const VkSampler first = images.samplerFor(base, held);
    ASSERT_NE(first, VK_NULL_HANDLE);
    EXPECT_EQ(images.samplerFor(base, held), first) << "an equal sampler state built a second device sampler";

    // -0.0F == +0.0F under Sampler's defaulted equality, so the hash must normalize zero or the cache would miss.
    Sampler negative_zero = base;
    negative_zero.lod_bias = -0.0F;
    EXPECT_EQ(images.samplerFor(negative_zero, held), first) << "equal sampler states hashed to different rows";

    Sampler anisotropic = base;
    anisotropic.anisotropy = 2.0F;
    const VkSampler second = images.samplerFor(anisotropic, held);
    ASSERT_NE(second, VK_NULL_HANDLE);
    EXPECT_NE(second, first);
    EXPECT_EQ(images.samplerFor(anisotropic, held), second);

    String why;
    Sampler nan = base;
    nan.lod_bias = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(images.samplerFor(nan, held, &why), VK_NULL_HANDLE);
    EXPECT_FALSE(why.empty());

    why = String{};
    Sampler inverted = base;
    inverted.min_lod = 2.0F;
    inverted.max_lod = 1.0F;
    EXPECT_EQ(images.samplerFor(inverted, held, &why), VK_NULL_HANDLE);
    EXPECT_FALSE(why.empty());

    why = String{};
    Sampler mirror = base;
    mirror.address_u = Sampler::AddressMode::MirrorClampToEdge;
    EXPECT_EQ(images.samplerFor(mirror, held, &why), VK_NULL_HANDLE);
    EXPECT_FALSE(why.empty());
    images.overrideSamplerMirrorClampToEdgeForTest(true, held);
    const VkSampler mirror_handle = images.samplerFor(mirror, held);
    ASSERT_NE(mirror_handle, VK_NULL_HANDLE);
    EXPECT_EQ(images.samplerFor(mirror, held), mirror_handle);

    const ContentImages::Progress progress = images.progress(held);
    EXPECT_GE(progress.sampler_lookups, 9U);

    images.destroy();
}

TEST(VkContentImagesTest, TheCacheKeepsTheFactsItWasCreatedWith)
{
    // OWNERSHIP: the image and sampler caches copy the session facts they answer from. A temporary facts value must
    // still serve later sampler lookups (ASan catches a retained raw pointer).
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table,
                              fixture.handles.device,
                              fixture.allocator,
                              vn::backend_vk::DeviceFacts{fixture.facts},
                              fixture.tokens,
                              held));

    Sampler anisotropic;
    anisotropic.anisotropy = 2.0F;
    EXPECT_NE(images.samplerFor(anisotropic, held), VK_NULL_HANDLE)
        << "the cache read facts that ended with the create call";
    images.destroy();
}

TEST(VkContentImagesTest, TwoTexturesInOneBatchAreBothPendingAndPublished)
{
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const sptr<Texture2D> first  = makeTexture();
    const sptr<Texture2D> second = makeTexture();
    const VkCommandBuffer commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);

    // AN ARBITRARY NON-ZERO ID: the cache consumes the coordinator's batch id and mints none of its own.
    const ContentImages::BatchId batch = 41U;
    String                       why;
    const ContentImages::TextureView first_view = images.viewFor(first, commands, batch, held, &why, nullptr);
    ASSERT_NE(first_view.view, VK_NULL_HANDLE) << std::string(reinterpret_cast<const char*>(why.data()), why.size());
    const ContentImages::TextureView second_view = images.viewFor(second, commands, batch, held, &why, nullptr);
    ASSERT_NE(second_view.view, VK_NULL_HANDLE) << std::string(reinterpret_cast<const char*>(why.data()), why.size());
    const ContentImages::TextureView first_again = images.viewFor(first, commands, batch, held, &why, nullptr);
    EXPECT_EQ(first_again.view, first_view.view) << "a second ask in the same batch recorded a second copy";
    EXPECT_EQ(first_again.owner.get(), first_view.owner.get());
    const ContentImages::Progress recorded = images.progress(held);
    EXPECT_EQ(recorded.pending, 2U);
    EXPECT_EQ(recorded.pending_bytes, 8U) << "two 1x1 RGBA8 uploads hold eight bytes";

    fixture.endCommand(commands);
    images.batchCompleted(batch, held);
    const ContentImages::Progress published = images.progress(held);
    EXPECT_EQ(published.pending, 0U);
    EXPECT_EQ(published.pending_bytes, 0U);
    EXPECT_EQ(published.live, 2U);
    EXPECT_EQ(published.live_bytes, 8U);

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, PendingTotalsFollowCompletedAbandonedReleasedUploads)
{
    // `progress()` used to walk every batch's pending maps on each `contentNumbers()` call. The totals are
    // now maintained at the places the pending books change, so this case moves them through every transition: record
    // in two batches, complete one, release a resident and a still-pending texture, and abandon the other batch.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const sptr<Texture2D> a = makeTexture();
    const sptr<Texture2D> b = makeTexture();
    const sptr<Texture2D> c = makeTexture();
    const sptr<Texture2D> d = makeTexture();
    const VkCommandBuffer commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);

    const ContentImages::BatchId batch_one = nextBatchId();
    const ContentImages::BatchId batch_two = nextBatchId();
    String                       why;
    ASSERT_NE(images.viewFor(a, commands, batch_one, held, &why, nullptr).view, VK_NULL_HANDLE);
    ASSERT_NE(images.viewFor(b, commands, batch_one, held, &why, nullptr).view, VK_NULL_HANDLE);
    ASSERT_NE(images.viewFor(c, commands, batch_two, held, &why, nullptr).view, VK_NULL_HANDLE);
    {
        const ContentImages::Progress first = images.progress(held);
        EXPECT_EQ(first.pending, 3U);
        EXPECT_EQ(first.pending_bytes, 12U);
        EXPECT_EQ(first.live, 0U);
    }
    fixture.endCommand(commands);

    images.batchCompleted(batch_one, held);
    {
        const ContentImages::Progress after_batch_one = images.progress(held);
        EXPECT_EQ(after_batch_one.pending, 1U) << "batch two's upload is still unproven";
        EXPECT_EQ(after_batch_one.pending_bytes, 4U);
        EXPECT_EQ(after_batch_one.live, 2U);
        EXPECT_EQ(after_batch_one.live_bytes, 8U);
    }

    // A RESIDENT RELEASE LEAVES THE LIVE TOTALS AND THE PENDING TOTALS ALREADY SPENT BY BATCH ONE ALONE.
    const std::size_t released_resident = images.releaseTexture(*a, held);
    EXPECT_EQ(released_resident, 1U);
    {
        const ContentImages::Progress after_release = images.progress(held);
        EXPECT_EQ(after_release.releases, 1U);
        EXPECT_EQ(after_release.live, 1U);
        EXPECT_EQ(after_release.live_bytes, 4U);
        EXPECT_EQ(after_release.pending, 1U);
        EXPECT_EQ(after_release.pending_bytes, 4U);
    }

    images.batchAbandoned(batch_two, held);
    {
        const ContentImages::Progress after_abandon = images.progress(held);
        EXPECT_EQ(after_abandon.pending, 0U);
        EXPECT_EQ(after_abandon.pending_bytes, 0U);
        EXPECT_EQ(after_abandon.live, 1U);
    }

    // A RELEASE WHILE THE COPY IS STILL PENDING TAKES IT OUT OF THE PENDING TOTALS TOO.
    const VkCommandBuffer commands_again = fixture.beginCommand();
    ASSERT_NE(commands_again, VK_NULL_HANDLE);
    const ContentImages::BatchId batch_three = nextBatchId();
    ASSERT_NE(images.viewFor(d, commands_again, batch_three, held, &why, nullptr).view, VK_NULL_HANDLE);
    EXPECT_EQ(images.progress(held).pending, 1U);
    fixture.endCommand(commands_again);
    EXPECT_EQ(images.releaseTexture(*d, held), 1U);
    {
        const ContentImages::Progress after_pending_release = images.progress(held);
        EXPECT_EQ(after_pending_release.pending, 0U);
        EXPECT_EQ(after_pending_release.pending_bytes, 0U);
        EXPECT_EQ(after_pending_release.live, 1U);
        EXPECT_EQ(after_pending_release.releases, 2U);
    }
    images.batchAbandoned(batch_three, held);

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, ReleasingResidentAndPendingRevisionsCountsEveryEntry)
{
    // `released` counts every entry a host release let go. A release that drops both the resident row and a
    // still-pending revision used to increment it once, hiding the second entry from the residency ledger.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const sptr<Texture2D> texture = makeTexture();
    String                why;
    {
        const VkCommandBuffer commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        const ContentImages::BatchId batch = nextBatchId();
        ASSERT_NE(images.viewFor(texture, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);
        fixture.endCommand(commands);
        images.batchCompleted(batch, held);
    }
    EXPECT_EQ(images.progress(held).live, 1U);

    // THE REVISION MOVES while the first row is resident: the new copy is pending, not yet published.
    auto replacement = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel = replacement->mipData(0);
    texel[0] = std::byte{ 0U };
    texel[1] = std::byte{ 0U };
    texel[2] = std::byte{ 255U };
    texel[3] = std::byte{ 255U };
    texture->setImage(replacement);

    {
        const VkCommandBuffer commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        const ContentImages::BatchId batch = nextBatchId();
        ASSERT_NE(images.viewFor(texture, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);
        fixture.endCommand(commands);
        const ContentImages::Progress pending = images.progress(held);
        EXPECT_EQ(pending.live, 1U);
        EXPECT_EQ(pending.pending, 1U);

        // BOTH ENTRIES GO WITH ONE RELEASE AND BOTH ARE COUNTED.
        EXPECT_EQ(images.releaseTexture(*texture, held), 2U);
        const ContentImages::Progress released = images.progress(held);
        EXPECT_EQ(released.live, 0U);
        EXPECT_EQ(released.live_bytes, 0U);
        EXPECT_EQ(released.pending, 0U);
        EXPECT_EQ(released.pending_bytes, 0U);
        EXPECT_EQ(released.releases, 2U) << "the resident row and the pending revision are two entries released";
        images.batchAbandoned(batch, held);
    }

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, APendingRevisionSupersededBeforeCompletionIsRetired)
{
    // `batchCompleted` only checked whether the source weak handle had expired; a live texture that had
    // moved to a newer revision left the old pending upload publishable, briefly making a stale row resident until the
    // frame-end sweep retired it. The pending copy is now retired directly, like the geometry stream table does.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock  content_lock;
    ContentImages images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const sptr<Texture2D> texture = makeTexture();
    String                why;
    const VkCommandBuffer commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    const ContentImages::BatchId batch = nextBatchId();
    ASSERT_NE(images.viewFor(texture, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);

    auto replacement = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel = replacement->mipData(0);
    texel[0] = std::byte{ 0U };
    texel[1] = std::byte{ 255U };
    texel[2] = std::byte{ 0U };
    texel[3] = std::byte{ 255U };
    texture->setImage(replacement);
    fixture.endCommand(commands);
    images.batchCompleted(batch, held);

    const ContentImages::Progress progress = images.progress(held);
    EXPECT_EQ(progress.live, 0U) << "a pending upload for a superseded revision was published";
    EXPECT_EQ(progress.live_bytes, 0U);
    EXPECT_EQ(progress.pending, 0U);
    EXPECT_EQ(progress.builds, 1U) << "the recorded copy remains a cumulative build";

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, ManyTexturesInOneBatchPromoteAndReplaceByIdentity)
{
    // Promotion used to fall back to a full walk of the resident texture table to find the row of the same
    // texture id, so a frame uploading N first-time textures paid O(N^2). The resident-by-id index makes every
    // promotion O(1); this case pins many distinct ids in one batch and the one-row replacement rule for a new
    // revision of an existing texture.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    constexpr std::size_t kTextureCount = 12U;
    ContentLock           content_lock;
    ContentImages         images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    std::vector<sptr<Texture2D>> textures;
    textures.reserve(kTextureCount);
    for (std::size_t index = 0U; index < kTextureCount; ++index) {
        textures.push_back(makeTexture());
    }

    const VkCommandBuffer commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    const ContentImages::BatchId batch = nextBatchId();
    String                       why;
    for (const sptr<Texture2D>& texture : textures) {
        ASSERT_NE(images.viewFor(texture, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);
    }
    {
        const ContentImages::Progress pending = images.progress(held);
        EXPECT_EQ(pending.pending, kTextureCount);
        EXPECT_EQ(pending.pending_bytes, kTextureCount * 4U);
    }
    fixture.endCommand(commands);
    images.batchCompleted(batch, held);
    {
        const ContentImages::Progress published = images.progress(held);
        EXPECT_EQ(published.pending, 0U);
        EXPECT_EQ(published.live, kTextureCount);
        EXPECT_EQ(published.live_bytes, kTextureCount * 4U);
        EXPECT_EQ(published.builds, kTextureCount);
    }

    // A NEW REVISION OF ONE TEXTURE REPLACES ITS ONE ROW: the index still maps the id to the new key, so the next
    // lookup and the host release both find the replacement.
    auto replacement = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel = replacement->mipData(0);
    texel[0] = std::byte{ 0U };
    texel[1] = std::byte{ 0U };
    texel[2] = std::byte{ 255U };
    texel[3] = std::byte{ 255U };
    textures.front()->setImage(replacement);

    const VkCommandBuffer commands_again = fixture.beginCommand();
    ASSERT_NE(commands_again, VK_NULL_HANDLE);
    const ContentImages::BatchId batch_again = nextBatchId();
    ASSERT_NE(images.viewFor(textures.front(), commands_again, batch_again, held, &why, nullptr).view, VK_NULL_HANDLE);
    fixture.endCommand(commands_again);
    images.batchCompleted(batch_again, held);
    {
        const ContentImages::Progress replaced = images.progress(held);
        EXPECT_EQ(replaced.live, kTextureCount) << "a revision replacement must keep one resident row per texture";
        EXPECT_EQ(replaced.live_bytes, kTextureCount * 4U);
        EXPECT_EQ(replaced.builds, kTextureCount + 1U);
    }

    EXPECT_EQ(images.releaseTexture(*textures.front(), held), 1U);
    {
        const ContentImages::Progress released = images.progress(held);
        EXPECT_EQ(released.live, kTextureCount - 1U);
        EXPECT_EQ(released.live_bytes, (kTextureCount - 1U) * 4U);
        EXPECT_EQ(released.releases, 1U);
    }

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, ARefusedUploadIsRememberedUntilReleaseOrNewRevision)
{
    // T71: a refused texture upload used to rebuild the image, memory, view, staging buffer and allocation on every
    // frame the texture was bound. The refusal is remembered by revision now, the later lookup answers the same
    // sentence without touching the pool, and a new revision or `releaseTexture` is the retry trigger.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock             content_lock;
    ContentImages           images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const VkCommandBuffer commands = fixture.beginCommand();
    ASSERT_NE(commands, VK_NULL_HANDLE);
    const ContentImages::BatchId batch   = nextBatchId();
    const sptr<Texture2D>        texture = makeTexture();

    int refusals = 0;
    fixture.allocator.setBlockCreator([&refusals](VkDevice, const VkMemoryAllocateInfo&, VkDeviceMemory*) {
        ++refusals;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    });

    String first_why;
    EXPECT_EQ(images.viewFor(texture, commands, batch, held, &first_why, nullptr).view, VK_NULL_HANDLE);
    ASSERT_FALSE(first_why.empty());
    ASSERT_GT(refusals, 0) << "the injection was never reached: the case proved nothing";
    const int after_first = refusals;

    String second_why;
    EXPECT_EQ(images.viewFor(texture, commands, batch, held, &second_why, nullptr).view, VK_NULL_HANDLE);
    EXPECT_EQ(second_why, first_why) << "the remembered refusal lost its sentence";
    EXPECT_EQ(refusals, after_first) << "the refused revision reached the allocator again";
    {
        const ContentImages::Progress progress = images.progress(held);
        EXPECT_EQ(progress.builds, 0U);
        EXPECT_EQ(progress.live, 0U);
        EXPECT_EQ(progress.pending, 0U);
    }

    // A NEW REVISION IS NEW PIXELS and retries; its own refusal is remembered separately.
    auto                       replacement = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel       = replacement->mipData(0);
    texel[0]                               = std::byte{ 0U };
    texel[1]                               = std::byte{ 0U };
    texel[2]                               = std::byte{ 255U };
    texel[3]                               = std::byte{ 255U };
    texture->setImage(replacement);
    String revised_why;
    EXPECT_EQ(images.viewFor(texture, commands, batch, held, &revised_why, nullptr).view, VK_NULL_HANDLE);
    ASSERT_GT(refusals, after_first) << "a new revision did not retry the refused upload";
    ASSERT_FALSE(revised_why.empty());
    const int after_revision = refusals;
    String    revised_again_why;
    EXPECT_EQ(images.viewFor(texture, commands, batch, held, &revised_again_why, nullptr).view, VK_NULL_HANDLE);
    EXPECT_EQ(revised_again_why, revised_why);
    EXPECT_EQ(refusals, after_revision) << "the refused new revision reached the allocator again";

    // A RECOVERED POOL DOES NOT RETROACTIVELY CLEAR THE REMEMBERED REFUSAL; releaseTexture is the retry door.
    fixture.allocator.setBlockCreator({});
    String still_refused_why;
    EXPECT_EQ(images.viewFor(texture, commands, batch, held, &still_refused_why, nullptr).view, VK_NULL_HANDLE);
    EXPECT_EQ(still_refused_why, revised_why);
    EXPECT_EQ(refusals, after_revision);
    EXPECT_EQ(images.releaseTexture(*texture, held), 0U) << "a refused revision is not a resident entry";

    String                           served_why;
    const ContentImages::TextureView view = images.viewFor(texture, commands, batch, held, &served_why, nullptr);
    ASSERT_NE(view.view, VK_NULL_HANDLE) << served_why.as_std_str();
    fixture.endCommand(commands);
    images.batchCompleted(batch, held);
    EXPECT_EQ(images.progress(held).live, 1U);

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

TEST(VkContentImagesTest, ABatchBookIsReusedAcrossFramesAndDroppedByCloseBatch)
{
    // A batch is a frame driver's book, opened when the driver's scratch is created and dropped by `closeBatch`. The
    // frame end clears the book's contents but keeps its storage for the next frame; erasing it per frame made every
    // driver's next upload rebuild the pending and retired maps. `batch_books` counts book creations.
    ImagesDevice fixture;
    if (!fixture.ready) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    ContentLock             content_lock;
    ContentImages           images;
    const ContentLock::Lock held = content_lock.lock();
    ASSERT_TRUE(images.create(fixture.table, fixture.handles.device, fixture.allocator, fixture.facts, fixture.tokens, held));

    const ContentImages::BatchId batch  = nextBatchId();
    const sptr<Texture2D>        first  = makeTexture();
    const sptr<Texture2D>        second = makeTexture();
    const sptr<Texture2D>        third  = makeTexture();
    String                       why;

    {
        const VkCommandBuffer commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        ASSERT_NE(images.viewFor(first, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);
        fixture.endCommand(commands);
    }
    EXPECT_EQ(images.progress(held).batch_books, 1U);
    images.batchCompleted(batch, held);
    EXPECT_EQ(images.progress(held).batch_books, 1U) << "completing the frame dropped the driver's book";

    {
        const VkCommandBuffer commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        ASSERT_NE(images.viewFor(second, commands, batch, held, &why, nullptr).view, VK_NULL_HANDLE);
        fixture.endCommand(commands);
    }
    EXPECT_EQ(images.progress(held).batch_books, 1U) << "the next frame built a second book for one driver";
    images.batchCompleted(batch, held);
    EXPECT_EQ(images.progress(held).live, 2U);

    images.closeBatch(batch, held);
    const ContentImages::BatchId replacement = nextBatchId();
    {
        const VkCommandBuffer commands = fixture.beginCommand();
        ASSERT_NE(commands, VK_NULL_HANDLE);
        ASSERT_NE(images.viewFor(third, commands, replacement, held, &why, nullptr).view, VK_NULL_HANDLE);
        fixture.endCommand(commands);
    }
    EXPECT_EQ(images.progress(held).batch_books, 2U) << "closeBatch did not drop the driver's book";
    images.batchCompleted(replacement, held);

    fixture.table.vkDestroyCommandPool(fixture.handles.device, fixture.pool, nullptr);
    fixture.pool = VK_NULL_HANDLE;
    images.destroy();
}

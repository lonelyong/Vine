/**
 * @brief `resolveAttachmentOps`'s per-attachment rule, tested with no device.
 *
 * What each case pins:
 *   - the GROUP spelling still answers every attachment (a pass that states nothing keeps working);
 *   - a stated per-attachment op overrides the group for ITS attachment only, which is the capability the per-role
 *     pair this replaced could not express;
 *   - `Load` on a set with no picture falls back to `Clear` (the same safety net the group rule had);
 *   - NO policy (`clear == nullopt`) clears nothing: a later pass loads the picture, and only a fresh set clears;
 *   - the depth entry is independent of the colour entries, and the clear values follow output-location order;
 *   - ONLY THE FRAME'S LAST WRITER RESOLVES (`resolvesSampleBuffers`): a pass a later pass writes again keeps its
 *     sample buffers, and the resolving one drops them - the rule that stopped the forward MSAA recipe's second and
 *     third passes blending onto samples the first had discarded.
 *
 * The function is pure, so this file is a build-time witness: drift in the rule is caught here instead of by a pixel
 * that "looks fine".
 */

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include <vine/backend_vk/internal/DynamicRendering.hpp>
#include <vine/graphics/AttachmentPolicy.hpp>
#include <vine/graphics/FrameDescription.hpp>

using vn::backend_vk::PassAttachmentOps;
using vn::backend_vk::PassAttachmentSet;
using vn::backend_vk::beginRendering;
using vn::backend_vk::loadOpOf;
using vn::backend_vk::resolveAttachmentOps;
using vn::backend_vk::storeOpOf;
using vn::backend_vk::resolvesSampleBuffers;
using vn::backend_vk::ResolvedAttachment;
using vn::graphics::AttachmentOps;
using vn::graphics::AttachmentPolicy;
using vn::graphics::LoadOp;
using vn::graphics::StoreOp;

namespace
{

constexpr std::size_t kColors = 3U;

/**
 * @brief Calls the rule with the storage a recorder owns (see `resolveAttachmentOps`).
 */
PassAttachmentOps decide(const bool preserve, const AttachmentPolicy* policy, std::array<ResolvedAttachment, kColors>& storage)
{
    return resolveAttachmentOps(preserve, policy, storage, storage.size());
}

/**
 * @brief What `beginRendering` stated, captured instead of recorded (this file has no device).
 *
 * @details
 * - THE TWO COMMANDS A PASS' ENTRY MAKES are the dependency (`vkCmdPipelineBarrier2`) and the instance
 *   (`vkCmdBeginRendering`); the table is a struct of function pointers, so a stand-in for those two is the whole
 *   device this rule needs.
 */
struct CapturedEntry {
    static inline std::array<VkAttachmentStoreOp, 4> color_store{};
    static inline std::array<VkImageView, 4>         color_resolve{};
    static inline std::size_t                        color_count = 0U;
    static inline VkAttachmentStoreOp                depth_store = VK_ATTACHMENT_STORE_OP_MAX_ENUM;

    static void reset() noexcept
    {
        color_store.fill(VK_ATTACHMENT_STORE_OP_MAX_ENUM);
        color_resolve.fill(VK_NULL_HANDLE);
        color_count = 0U;
        depth_store = VK_ATTACHMENT_STORE_OP_MAX_ENUM;
    }
};

void VKAPI_CALL ignoreDependency(VkCommandBuffer, const VkDependencyInfo*) noexcept
{}

void VKAPI_CALL captureInstance(VkCommandBuffer, const VkRenderingInfo* info) noexcept
{
    CapturedEntry::color_count = info->colorAttachmentCount;
    for (std::uint32_t index = 0; index < info->colorAttachmentCount && index < 4U; ++index) {
        CapturedEntry::color_store[index]   = info->pColorAttachments[index].storeOp;
        CapturedEntry::color_resolve[index] = info->pColorAttachments[index].resolveImageView;
    }
    if (info->pDepthAttachment != nullptr) {
        CapturedEntry::depth_store = info->pDepthAttachment->storeOp;
    }
}

/**
 * @brief Records one pass' entry over a hand-built attachment set (one colour attachment, optionally a resolve).
 *
 * @details
 * - The IMAGES ARE FAKE HANDLES: the rule reads "is there a picture", which is the role's own emptiness, and nothing
 *   here reaches a driver.
 *
 * @param with_picture Whether the set resolves into a single-sample picture (i.e. this pass is the resolve).
 */
void recordEntry(const bool with_picture)
{
    static const VkImage     s_sample_image  = reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(1));
    static const VkImage     s_picture_image = reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(2));
    static const VkImageView s_sample_view   = reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(3));
    static const VkImageView s_picture_view  = reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(4));
    static const vn::backend_vk::ImageLayout s_sample_from[1]{ vn::backend_vk::ImageLayout::ColorAttachment };
    static const vn::backend_vk::ImageLayout s_picture_from[1]{ vn::backend_vk::ImageLayout::ColorAttachment };
    static const VkImage     s_picture_images[1]{ s_picture_image };
    static const VkImageView s_picture_views[1]{ s_picture_view };

    const VkImage     colors[1]{ s_sample_image };
    const VkImageView views[1]{ s_sample_view };

    PassAttachmentSet attachments;
    attachments.extent = VkExtent2D{ 16U, 16U };
    attachments.color  = vn::backend_vk::PassRole{ colors, views, s_sample_from };
    if (with_picture) {
        attachments.picture = vn::backend_vk::PassRole{ s_picture_images, s_picture_views, s_picture_from };
    }

    std::array<ResolvedAttachment, 1> storage{};
    const PassAttachmentOps           load = resolveAttachmentOps(true, nullptr, storage, 1U);

    VolkDeviceTable table{};
    table.vkCmdPipelineBarrier2 = &ignoreDependency;
    table.vkCmdBeginRendering   = &captureInstance;

    CapturedEntry::reset();
    beginRendering(table, VK_NULL_HANDLE, attachments, load, nullptr);
}

} // namespace

TEST(AttachmentOpsTest, TheGroupSpellingAnswersEveryAttachment)
{
    std::array<ResolvedAttachment, kColors> storage{};
    const AttachmentPolicy                  policy; // clears both dimensions, the ordinary frame start

    const PassAttachmentOps load = decide(true, &policy, storage);

    ASSERT_EQ(load.color.size(), kColors);
    for (const ResolvedAttachment& op : load.color) {
        EXPECT_EQ(op.load, LoadOp::Clear);
        EXPECT_EQ(op.store, StoreOp::Store);
    }
    EXPECT_EQ(load.depth.load, LoadOp::Clear);
    EXPECT_EQ(load.depth.store, StoreOp::Store);
}

TEST(AttachmentOpsTest, APerAttachmentOpOverridesItsOwnAttachment)
{
    std::array<ResolvedAttachment, kColors> storage{};
    AttachmentPolicy                        policy;
    policy.color_ops = {
        AttachmentOps{ LoadOp::Load,     StoreOp::Store    },
        AttachmentOps{ LoadOp::DontCare, StoreOp::DontCare }
    };

    const PassAttachmentOps load = decide(true, &policy, storage);

    ASSERT_EQ(load.color.size(), kColors);
    EXPECT_EQ(load.color[0].load, LoadOp::Load) << "attachment 0 keeps what it holds";
    EXPECT_EQ(load.color[0].store, StoreOp::Store);
    EXPECT_EQ(load.color[1].load, LoadOp::DontCare) << "attachment 1's contents are not worth reading";
    EXPECT_EQ(load.color[1].store, StoreOp::DontCare);
    EXPECT_EQ(load.color[2].load, LoadOp::Clear) << "an attachment the pass did not state follows the group";
    EXPECT_EQ(load.color[2].store, StoreOp::Store);
}

TEST(AttachmentOpsTest, NoAnnouncementKeepsThePicture)
{
    std::array<ResolvedAttachment, kColors> kept_storage{};
    std::array<ResolvedAttachment, kColors> fresh_storage{};

    // A PASS THAT ANNOUNCES NOTHING CLEARS NOTHING: a later pass into a set that already holds a picture loads it.
    const PassAttachmentOps kept = decide(true, nullptr, kept_storage);
    for (const ResolvedAttachment& op : kept.color) {
        EXPECT_EQ(op.load, LoadOp::Load) << "no policy is not a request to clear";
        EXPECT_EQ(op.store, StoreOp::Store);
    }
    EXPECT_EQ(kept.depth.load, LoadOp::Load);

    // ...but a FRESH set has nothing to keep, so the same announcement still answers Clear (the safety net).
    const PassAttachmentOps fresh = decide(false, nullptr, fresh_storage);
    for (const ResolvedAttachment& op : fresh.color) {
        EXPECT_EQ(op.load, LoadOp::Clear) << "an attachment with no picture cannot be loaded";
    }
    EXPECT_EQ(fresh.depth.load, LoadOp::Clear);
}

TEST(AttachmentOpsTest, AStatedLoadOnAFreshSetFallsBackToClear)
{
    std::array<ResolvedAttachment, kColors> storage{};
    AttachmentPolicy                        policy;
    policy.color_ops = {
        AttachmentOps{ LoadOp::Load, StoreOp::Store }
    };
    policy.depth_op = AttachmentOps{ LoadOp::Load, StoreOp::DontCare };

    const PassAttachmentOps load = decide(false, &policy, storage);

    EXPECT_EQ(load.color[0].load, LoadOp::Clear) << "there is no picture to keep, so Load cannot be honoured";
    EXPECT_EQ(load.depth.load, LoadOp::Clear) << "the depth gets the same safety net";
    EXPECT_EQ(load.depth.store, StoreOp::DontCare) << "the store is the pass' own and the fallback does not touch it";
}

TEST(AttachmentOpsTest, ADepthOpIsIndependentOfTheColours)
{
    std::array<ResolvedAttachment, kColors> storage{};
    AttachmentPolicy                        policy;
    policy.clear_color  = false; // the HUD case: keep the picture, own the depth
    policy.depth_op = AttachmentOps{ LoadOp::Clear, StoreOp::DontCare };

    const PassAttachmentOps load = decide(true, &policy, storage);

    for (const ResolvedAttachment& op : load.color) {
        EXPECT_EQ(op.load, LoadOp::Load) << "the colour group keeps what it holds";
    }
    EXPECT_EQ(load.depth.load, LoadOp::Clear) << "the depth op overrides the group on its own attachment";
    EXPECT_EQ(load.depth.store, StoreOp::DontCare);
}

TEST(AttachmentOpsTest, TheClearValuesFollowTheAttachmentOrder)
{
    std::array<ResolvedAttachment, kColors> storage{};
    AttachmentPolicy                        policy;
    policy.color        = vn::Colorf(0.25F, 0.5F, 0.75F, 1.0F);
    policy.extra_colors = { vn::Colorf(0.1F, 0.2F, 0.3F, 0.4F) };

    const PassAttachmentOps load = decide(false, &policy, storage);

    EXPECT_FLOAT_EQ(load.color[0].clear.color.float32[0], 0.25F);
    EXPECT_FLOAT_EQ(load.color[1].clear.color.float32[1], 0.2F);
    EXPECT_FLOAT_EQ(load.color[2].clear.color.float32[0], 0.0F) << "an unstated attachment is transparent black";
    EXPECT_FLOAT_EQ(load.depth.clear.depthStencil.depth, 0.0F) << "reverse-Z: the far plane is 0";
}

/*
 * @brief ONLY THE FRAME'S LAST WRITER RESOLVES: a pass whose target a later pass writes again keeps its samples.
 *
 * The resolve consumes the sample buffers, and their store is dropped when it does. Which pass resolves was derived
 * from "this target is multisampled" - true of EVERY pass into it - so the first pass' samples were discarded while
 * the next pass loaded them. The frame's own answer is "nothing later writes this target", and a single-sampled set
 * has nothing to resolve whatever its position.
 */
TEST(AttachmentOpsTest, OnlyTheFramesLastWriterResolvesTheSampleBuffers)
{
    EXPECT_FALSE(resolvesSampleBuffers(/*multisampled=*/true, /*last_writer=*/false))
        << "a pass a later pass writes again must keep its sample buffers for that pass to load";
    EXPECT_TRUE(resolvesSampleBuffers(/*multisampled=*/true, /*last_writer=*/true))
        << "the last writer's samples are consumed by the resolve, so nothing may read them afterwards";
    EXPECT_FALSE(resolvesSampleBuffers(/*multisampled=*/false, /*last_writer=*/true))
        << "a single-sampled set has no sample buffers and nothing to resolve";
}

/*
 * @brief A RESOLVED role is the one whose contents are dropped: the entry states Store otherwise.
 *
 * The store lowering lives where the resolve is known (`beginRendering`), so this case reads what the rendering
 * instance actually states over a hand-built attachment set - the half `resolvesSampleBuffers` feeds.
 */
TEST(AttachmentOpsTest, AResolvedRoleDoesNotStoreItsSampleBuffers)
{
    recordEntry(/*with_picture=*/false);
    ASSERT_EQ(CapturedEntry::color_count, std::size_t{ 1 });
    EXPECT_EQ(CapturedEntry::color_store[0], VK_ATTACHMENT_STORE_OP_STORE)
        << "a pass that does not resolve is the only writer of its samples, so they have to survive it";
    EXPECT_EQ(CapturedEntry::color_resolve[0], static_cast<VkImageView>(VK_NULL_HANDLE))
        << "a non-resolving pass must not name a resolve target";

    recordEntry(/*with_picture=*/true);
    ASSERT_EQ(CapturedEntry::color_count, std::size_t{ 1 });
    EXPECT_EQ(CapturedEntry::color_store[0], VK_ATTACHMENT_STORE_OP_DONT_CARE)
        << "the resolve is the only reader of a sample buffer, so keeping it buys nothing";
    EXPECT_NE(CapturedEntry::color_resolve[0], static_cast<VkImageView>(VK_NULL_HANDLE))
        << "a resolving pass names the picture it resolves into";
}


/*
 * @brief THE RESOLVE DECISION IS PER ATTACHMENT: an entry without a resolve VIEW is not consumed by a resolver.
 *
 * A picture role that names an image but no view (or names fewer pictures than colours) leaves that attachment
 * unresolved; its sample buffer must therefore still be STORED. The old rule looked only at whether the picture role
 * was non-empty and discarded every colour sample buffer, including one nothing resolved.
 */
TEST(AttachmentOpsTest, AColourWithoutAResolveViewKeepsItsStore)
{
    static const VkImage s_sample_images[2]{ reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(1)),
                                             reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(2)) };
    static const VkImageView s_sample_views[2]{ reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(3)),
                                                reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(4)) };
    static const VkImageView s_picture_view = reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(5));
    static const vn::backend_vk::ImageLayout s_from[2]{ vn::backend_vk::ImageLayout::ColorAttachment,
                                                        vn::backend_vk::ImageLayout::ColorAttachment };

    const VkImage     picture_images[2]{ reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(6)),
                                        reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(7)) };
    const VkImageView picture_views[2]{ s_picture_view, VK_NULL_HANDLE };
    PassAttachmentSet attachments;
    attachments.extent  = VkExtent2D{ 16U, 16U };
    attachments.color   = vn::backend_vk::PassRole{ s_sample_images, s_sample_views, s_from };
    attachments.picture = vn::backend_vk::PassRole{ picture_images, picture_views, s_from };

    std::array<ResolvedAttachment, 2> storage{};
    const PassAttachmentOps           ops = resolveAttachmentOps(true, nullptr, storage, 2U);
    VolkDeviceTable                   table{};
    table.vkCmdPipelineBarrier2 = &ignoreDependency;
    table.vkCmdBeginRendering   = &captureInstance;

    CapturedEntry::reset();
    beginRendering(table, VK_NULL_HANDLE, attachments, ops, nullptr);
    ASSERT_EQ(CapturedEntry::color_count, std::size_t{ 2 });
    EXPECT_EQ(CapturedEntry::color_store[0], VK_ATTACHMENT_STORE_OP_DONT_CARE)
        << "the attachment with a resolve view is consumed by its resolver";
    EXPECT_NE(CapturedEntry::color_resolve[0], VK_NULL_HANDLE);
    EXPECT_EQ(CapturedEntry::color_store[1], VK_ATTACHMENT_STORE_OP_STORE)
        << "an attachment without a resolve view must keep its samples";
    EXPECT_EQ(CapturedEntry::color_resolve[1], VK_NULL_HANDLE);
}

TEST(AttachmentOpsTest, ADepthWithoutAResolveViewKeepsItsStore)
{
    static const VkImage s_sample_image  = reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(8));
    static const VkImageView s_sample_view = reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(9));
    static const VkImage s_picture_image = reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(10));
    static const vn::backend_vk::ImageLayout s_from = vn::backend_vk::ImageLayout::DepthAttachment;

    PassAttachmentSet attachments;
    attachments.extent              = VkExtent2D{ 16U, 16U };
    attachments.depth.image         = s_sample_image;
    attachments.depth.view          = s_sample_view;
    attachments.depth.from          = s_from;
    attachments.depth_picture.image = s_picture_image;
    attachments.depth_picture.view  = VK_NULL_HANDLE;
    attachments.depth_picture.from  = s_from;

    PassAttachmentOps ops{};
    ops.depth.load  = LoadOp::Load;
    ops.depth.store = StoreOp::Store;
    VolkDeviceTable table{};
    table.vkCmdPipelineBarrier2 = &ignoreDependency;
    table.vkCmdBeginRendering   = &captureInstance;

    CapturedEntry::reset();
    beginRendering(table, VK_NULL_HANDLE, attachments, ops, nullptr);
    EXPECT_EQ(CapturedEntry::depth_store, VK_ATTACHMENT_STORE_OP_STORE)
        << "a depth picture without a resolve view is not consumed, so its store must survive";
}

/**
 * @brief The neutral load/store ops become Vulkan's attachment enums one to one.
 *
 * The instance's `loadOp` / `storeOp` come from these two functions (see `beginRendering`), so a neutral op the engine
 * states cannot arrive at the driver as another operation.
 */
TEST(AttachmentOpsTest, LoadAndStoreOperationsMapOneToOne)
{
    EXPECT_EQ(loadOpOf(LoadOp::Load), VK_ATTACHMENT_LOAD_OP_LOAD);
    EXPECT_EQ(loadOpOf(LoadOp::Clear), VK_ATTACHMENT_LOAD_OP_CLEAR);
    EXPECT_EQ(loadOpOf(LoadOp::DontCare), VK_ATTACHMENT_LOAD_OP_DONT_CARE);

    EXPECT_EQ(storeOpOf(StoreOp::Store), VK_ATTACHMENT_STORE_OP_STORE);
    EXPECT_EQ(storeOpOf(StoreOp::DontCare), VK_ATTACHMENT_STORE_OP_DONT_CARE);
}

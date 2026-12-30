/**
 * @brief The pure target request/policy value and attachment wrappers: validation order, cleared-cause mask and the
 *        single-size colour columns.
 */

#include <gtest/gtest.h>

#include <cstdint>

#include <vine/Ptr.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/backend_vk/internal/TargetPolicy.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderAbi.hpp>

namespace
{

using vn::sptr;
using vn::backend_vk::ColorAttachments;
using vn::backend_vk::DepthAttachment;
using vn::backend_vk::DeviceFacts;
using vn::backend_vk::TargetLenderFacts;
using vn::backend_vk::TargetObjects;
using vn::backend_vk::TargetPolicyAnswer;
using vn::backend_vk::TargetRefusalCause;
using vn::backend_vk::TargetRequest;
using vn::graphics::RenderTarget;

DeviceFacts basicFacts()
{
    DeviceFacts facts;
    facts.max_target_extent      = 64U;
    facts.max_color_attachments  = 4U;
    facts.supported_sample_counts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT;
    facts.depth_resolve_supported = true;
    facts.buildable_color_formats =
      (1U << static_cast<std::uint32_t>(RenderTarget::ColorFormat::RGBA8)) |
      (1U << static_cast<std::uint32_t>(RenderTarget::ColorFormat::R8));
    return facts;
}

sptr<RenderTarget> colourTarget(const int width, const int height)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setSize(width, height);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    return target;
}

bool clearedFor(const TargetPolicyAnswer& answer, const TargetRefusalCause cause) noexcept
{
    return (answer.cleared_causes & vn::backend_vk::targetCauseBit(cause)) != 0U;
}

} // namespace

TEST(TargetPolicyTest, AValidRequestPlansARebuildAndClearsOnlyTheConditionsItChecked)
{
    const DeviceFacts facts = basicFacts();
    auto              target = colourTarget(16, 16);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    TargetRequest     request;
    vn::backend_vk::extractTargetRequest(*target, request);
    const TargetPolicyAnswer answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);

    EXPECT_FALSE(answer.refused);
    EXPECT_EQ(answer.action, vn::backend_vk::TargetAction::Rebuild);
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::SizeUnknown));
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::Extent));
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::Samples));
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::SamplesDepth));
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::TooManyColors));
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::ColorFormat));
    EXPECT_FALSE(clearedFor(answer, TargetRefusalCause::BorrowSamples));
    EXPECT_FALSE(clearedFor(answer, TargetRefusalCause::BorrowSource));
    EXPECT_TRUE(answer.keeps_own_picture);
}

TEST(TargetPolicyTest, EachRefusalIsItsOwnCauseAndKeepsTheLimit)
{
    DeviceFacts facts  = basicFacts();
    auto        target = colourTarget(16, 16);
    TargetRequest request;

    target->setSize(65, 16);
    vn::backend_vk::extractTargetRequest(*target, request);
    TargetPolicyAnswer answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::Extent);
    ASSERT_TRUE(answer.refusal.limit.has_value());
    EXPECT_EQ(answer.refusal.limit->requested, 65U);
    EXPECT_EQ(answer.refusal.limit->supported, 64U);
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::SizeUnknown));
    EXPECT_FALSE(clearedFor(answer, TargetRefusalCause::Extent));

    target = colourTarget(16, 16);
    target->setSamples(3);
    vn::backend_vk::extractTargetRequest(*target, request);
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::Samples);
    EXPECT_TRUE(clearedFor(answer, TargetRefusalCause::Extent));
    EXPECT_FALSE(clearedFor(answer, TargetRefusalCause::Samples));

    target = colourTarget(16, 16);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    target->setSamples(4);
    target->setDepthPromotion(true);
    facts.depth_resolve_supported = false;
    vn::backend_vk::extractTargetRequest(*target, request);
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::SamplesDepth);

    facts                  = basicFacts();
    facts.max_color_attachments = 2U;
    target                 = colourTarget(16, 16);
    target->attachColor(RenderTarget::ColorFormat::R8);
    target->attachColor(RenderTarget::ColorFormat::R8);
    vn::backend_vk::extractTargetRequest(*target, request);
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::TooManyColors);

    facts                         = basicFacts();
    facts.buildable_color_formats = 0U;
    target                        = colourTarget(16, 16);
    vn::backend_vk::extractTargetRequest(*target, request);
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::ColorFormat);
    ASSERT_TRUE(answer.refusal.color_format.has_value());
    EXPECT_EQ(*answer.refusal.color_format, RenderTarget::ColorFormat::RGBA8);
}

TEST(TargetPolicyTest, BorrowValidationUsesLenderFactsWithoutLiveHandles)
{
    const DeviceFacts facts = basicFacts();
    auto              target = colourTarget(16, 16);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    TargetRequest request;

    vn::backend_vk::extractTargetRequest(*target, request);
    request.lender.requested = true;
    request.lender.is_self   = true;
    TargetPolicyAnswer answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::BorrowSource);

    target->setSamples(4);
    vn::backend_vk::extractTargetRequest(*target, request);
    request.lender.requested = true;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::BorrowSamples);

    target = colourTarget(16, 16);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    vn::backend_vk::extractTargetRequest(*target, request);
    request.lender.requested = true;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::BorrowSource);

    request.lender.built       = true;
    request.lender.has_depth   = true;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::BorrowUnreadable);

    request.lender.has_picture        = true;
    request.lender.picture_view_valid = true;
    request.lender.width              = 8;
    request.lender.height             = 8;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    ASSERT_TRUE(answer.refused);
    EXPECT_EQ(answer.refusal.cause, TargetRefusalCause::BorrowExtent);

    request.lender.width  = 16;
    request.lender.height = 16;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, nullptr, false);
    EXPECT_FALSE(answer.refused);
    EXPECT_FALSE(answer.keeps_own_picture) << "a borrower never keeps its own depth picture";
}

TEST(TargetPolicyTest, ABorrowEdgeChangeForcesARebuildAndAnUnusableExtentBeatsIt)
{
    const DeviceFacts facts = basicFacts();
    auto              target = colourTarget(16, 16);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    TargetRequest request;
    vn::backend_vk::extractTargetRequest(*target, request);
    const vn::backend_vk::TargetDesc current = request.wanted;

    TargetPolicyAnswer answer = vn::backend_vk::evaluateTargetRequest(request, facts, &current, true);
    EXPECT_FALSE(answer.refused);
    EXPECT_EQ(answer.action, vn::backend_vk::TargetAction::None);

    request.borrow_edge_moved = true;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, &current, true);
    EXPECT_EQ(answer.action, vn::backend_vk::TargetAction::Rebuild);

    request.wanted.width  = 0;
    answer = vn::backend_vk::evaluateTargetRequest(request, facts, &current, true);
    EXPECT_FALSE(answer.refused);
    EXPECT_EQ(answer.action, vn::backend_vk::TargetAction::Repair);
    EXPECT_EQ(answer.reason, vn::backend_vk::RepairReason::SizeUnknown);
}

TEST(TargetPolicyTest, ColourAndDepthWrappersKeepTheirColumnsAndStateInStep)
{
    ColorAttachments colours;
    colours.resizePictures(2U);
    colours.resizeSamples(2U);
    EXPECT_EQ(colours.pictureCount(), 2U);
    EXPECT_EQ(colours.pictureImages().size(), 2U);
    EXPECT_EQ(colours.pictureMemory().size(), 2U);
    EXPECT_EQ(colours.pictureViews().size(), 2U);
    EXPECT_EQ(colours.pictureTokens().size(), 2U);
    EXPECT_EQ(colours.pictureLayouts().size(), 2U);
    EXPECT_EQ(colours.sampleCount(), 2U);
    EXPECT_EQ(colours.sampleImages().size(), 2U);
    EXPECT_EQ(colours.sampleMemory().size(), 2U);
    EXPECT_EQ(colours.sampleViews().size(), 2U);
    EXPECT_EQ(colours.sampleTokens().size(), 2U);
    EXPECT_EQ(colours.sampleLayouts().size(), 2U);
    colours.clear();
    EXPECT_EQ(colours.pictureCount(), 0U);
    EXPECT_EQ(colours.sampleCount(), 0U);

    DepthAttachment depth;
    EXPECT_FALSE(depth.isOwned());
    EXPECT_FALSE(depth.isBorrowed());
    DepthAttachment::Owned owned;
    owned.image = reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(1U));
    owned.view  = reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(2U));
    depth.setOwned(owned);
    EXPECT_TRUE(depth.isOwned());
    EXPECT_FALSE(depth.isBorrowed());
    ASSERT_NE(depth.owned(), nullptr);
    EXPECT_EQ(depth.owned()->image, owned.image);

    const auto lender = std::make_shared<TargetObjects>();
    depth.setBorrowed(lender, vn::backend_vk::ResourceToken{ 7U });
    EXPECT_TRUE(depth.isBorrowed());
    EXPECT_FALSE(depth.isOwned());
    ASSERT_NE(depth.borrowed(), nullptr);
    EXPECT_EQ(depth.borrowed()->picture_token.value, 7U);
    EXPECT_EQ(depth.borrowed()->lender.lock(), lender);
    depth.clear();
    EXPECT_FALSE(depth.isOwned());
    EXPECT_FALSE(depth.isBorrowed());
}

TEST(TargetPolicyTest, BatchedDrawsRequiresBothIndirectFeaturesAndStorageRange)
{
    DeviceFacts facts = basicFacts();
    const auto supported = [](const DeviceFacts& candidate) {
        return vn::backend_vk::capabilitiesFromFacts(candidate, false).features.supports(
          vn::graphics::Features::Feature::BatchedDraws);
    };
    EXPECT_FALSE(supported(facts));
    facts.multi_draw_indirect = true;
    EXPECT_FALSE(supported(facts)) << "multiDrawIndirect alone is not enough";
    facts.draw_indirect_first_instance = true;
    EXPECT_TRUE(supported(facts));
    facts.max_storage_buffer_range = sizeof(vn::graphics::VineDrawBlock) - 1U;
    EXPECT_FALSE(supported(facts)) << "a storage range below one record cannot hold the batch buffer";
    facts.max_storage_buffer_range = sizeof(vn::graphics::VineDrawBlock);
    EXPECT_TRUE(supported(facts));
}

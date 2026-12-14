/**
 * @file
 * @brief A pass' attachment state is ONE value, and its three named policies say exactly their dimensions.
 *
 * The declaration used to keep six loose fields (a group clear flag per dimension, the group's colour, the extra
 * colours and one per-attachment override per dimension) whose interaction was a precedence rule in prose, and the
 * engine then TRANSLATED them into the `AttachmentPolicy` the frame value carries. These cases pin the shape that
 * replaced it: a host writes one value, the frame carries that same value, and the three ways of saying "not the
 * default" are named instead of spelled.
 *
 * The load-bearing assertions are the ones a translation could silently get wrong:
 * - a Scene pass that states NOTHING still clears (its kind's policy), while one that states `drawOver()` does not -
 *   the difference between "says nothing" and "says clear nothing";
 * - the policy a host states reaches the frame value with its flags, colour, extra colours and per-attachment ops
 *   UNCHANGED, so a reader of `PassDraw` is reading what the host wrote;
 * - `AttachmentPolicy{}` is the module's default clear, which is what makes "states the default" and "states nothing"
 *   answer the same colour.
 */

#include <vine/graphics/AttachmentPolicy.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>

#include <vine/Color.hpp>
#include <vine/intrusive_ptr.hpp>

#include <gtest/gtest.h>

#include "PlanTestSupport.hpp"

using namespace vn::graphics;
using vn::intrusive_ptr;

namespace
{

/// @brief A pass declaration of the ordinary kind (Scene) with the content and camera a describe() needs.
PassDesc scenePass(const intrusive_ptr<Camera>& camera, const intrusive_ptr<Scene>& content, const intrusive_ptr<RenderTarget>& target)
{
    PassDesc desc;
    desc.name    = u8"stated";
    desc.camera  = camera;
    desc.content = content;
    desc.target  = Target::explicitTarget(target);
    return desc;
}

/// @brief A colour target with one colour attachment, which is what a clear needs to land on.
intrusive_ptr<RenderTarget> colourTarget()
{
    auto target = vn::make_intrusive<RenderTarget>();
    target->setSize(64, 36);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    return target;
}

} // namespace

/*
 * @brief The default policy IS the module's default clear, which is the #333333 grey and both dimensions on.
 *
 * This is what lets a pass that states nothing and a pass that states the default answer the same colour: the value's
 * initialiser is the default clear, not an "unset" placeholder that a reader has to translate.
 */
TEST(AttachmentPolicyTest, ADefaultPolicyIsTheModulesDefaultClear)
{
    const AttachmentPolicy stated;

    EXPECT_TRUE(stated.clear_color);
    EXPECT_TRUE(stated.clear_depth);
    EXPECT_TRUE(stated.statesAnything()) << "the default policy announces a clear";
    EXPECT_EQ(stated.color, AttachmentPolicy::defaultClearColor()) << "attachment 0 clears to the module's grey";
    EXPECT_EQ(stated.color, vn::Color(51, 51, 51, 255).toLinear()) << "and that grey is #333333, decoded once";
    EXPECT_TRUE(stated.extra_colors.empty()) << "an unstated attachment past the first is not the grey";
    EXPECT_TRUE(stated.color_ops.empty());
    EXPECT_FALSE(stated.depth_op.has_value());
}

/*
 * @brief Each named policy states ONE combination, and `statesAnything()` answers the announcement question.
 */
TEST(AttachmentPolicyTest, TheNamedPoliciesSayExactlyTheirDimensions)
{
    const AttachmentPolicy depth_only = AttachmentPolicy::depthOnly();
    EXPECT_FALSE(depth_only.clear_color) << "the picture underneath stays";
    EXPECT_TRUE(depth_only.clear_depth) << "the box' depth is the pass' own";
    EXPECT_TRUE(depth_only.statesAnything());

    const AttachmentPolicy colour_only = AttachmentPolicy::colorOnly();
    EXPECT_TRUE(colour_only.clear_color);
    EXPECT_FALSE(colour_only.clear_depth) << "clearing the colour does not imply the depth";
    EXPECT_TRUE(colour_only.statesAnything());

    const vn::Colorf red = vn::Color(255, 0, 0, 255).toLinear();
    EXPECT_EQ(AttachmentPolicy::colorOnly(red).color, red) << "the colour a host states is the colour it gets";

    const AttachmentPolicy over = AttachmentPolicy::drawOver();
    EXPECT_FALSE(over.clear_color);
    EXPECT_FALSE(over.clear_depth);
    EXPECT_FALSE(over.statesAnything()) << "drawing over is the same announcement as stating no policy at all";

    // A per-attachment op is a statement even with both group flags off - "load both, discard one" is what a backend
    // has to receive.
    AttachmentPolicy loaded = AttachmentPolicy::drawOver();
    loaded.color_ops = { vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Load, vn::graphics::StoreOp::DontCare } };
    EXPECT_TRUE(loaded.statesAnything());
}

/*
 * @brief "States nothing" and "states it clears nothing" are DIFFERENT declarations, and the engine keeps them apart.
 *
 * The first gets its kind's policy (a Scene pass clears both attachments); the second draws over what the target
 * already holds. Reading one as the other is the defect this pair exists to catch - it is how a composite silently
 * wiped the picture it was drawn over.
 */
TEST(AttachmentPolicyTest, ASilentScenePassClearsAndOneThatDrawsOverDoesNot)
{
    auto engine = intrusive_ptr<RenderEngine>(new RenderEngine());

    auto camera  = vn::make_intrusive<Camera>();
    auto content = vn::test::emptySceneForTest();
    auto target  = colourTarget();

    // ① silence: the kind's policy, which for a Scene pass is "clear both to the module's grey".
    const auto silent = vn::test::applyPassForTest(*engine, scenePass(camera, content, target));
    ASSERT_NE(silent, nullptr);
    EXPECT_TRUE(silent->isClearEnabled());
    EXPECT_TRUE(silent->shouldClearDepth());
    EXPECT_EQ(silent->clearColor(0), AttachmentPolicy::defaultClearColor());

    // ...and it ANNOUNCES that to the backend: the kind's policy is a carried value, not a local convention. A pass
    // whose clear never reached PassDraw is a pass a backend loads, which is the defect this arm exists to catch.
    PassDraw silent_value;
    ASSERT_TRUE(silent->describe(content.get(), silent_value));
    ASSERT_TRUE(silent_value.attachment_policy.has_value()) << "a silent Scene pass announces its kind's clear";
    EXPECT_TRUE(silent_value.attachment_policy->clear_color);
    EXPECT_TRUE(silent_value.attachment_policy->clear_depth);
    EXPECT_EQ(silent_value.attachment_policy->color, AttachmentPolicy::defaultClearColor());

    // ② a stated "clear nothing": the same pass, drawing over the picture the target already holds.
    PassDesc stated = scenePass(camera, content, target);
    stated.name     = u8"stated";
    stated.attachments = AttachmentPolicy::drawOver();
    const auto over = vn::test::applyPassForTest(*engine, stated);
    ASSERT_NE(over, nullptr);
    EXPECT_FALSE(over->isClearEnabled());
    EXPECT_FALSE(over->shouldClearDepth());

    // ③ a stated colour clear that keeps the depth: ONE dimension, and the other is not implied either way.
    PassDesc colour_only_desc = scenePass(camera, content, target);
    colour_only_desc.name     = u8"colour_only";
    colour_only_desc.attachments = AttachmentPolicy::colorOnly(vn::Color(10, 20, 30, 255).toLinear());
    const auto colour_only = vn::test::applyPassForTest(*engine, colour_only_desc);
    ASSERT_NE(colour_only, nullptr);
    EXPECT_TRUE(colour_only->isClearEnabled());
    EXPECT_FALSE(colour_only->shouldClearDepth()) << "the depth flag is the policy's, not a consequence of the colour one";
    EXPECT_EQ(colour_only->clearColor(0), vn::Color(10, 20, 30, 255).toLinear());
    EXPECT_EQ(colour_only->clearColor(1), vn::Color(0, 0, 0, 0).toLinear())
        << "an attachment the policy does not state stays transparent black";
}

/*
 * @brief The policy a host states is the policy the frame value CARRIES - every field, not a re-derived subset.
 *
 * `RenderPass::attachmentPolicy()` used to rebuild the value out of six declarations fields; it now answers the
 * declaration's own value. A value edited on the way (a flag recomputed from the kind, an op dropped, the colour
 * replaced by a kind default) would make `PassDraw` a second, staler statement - the shape a backend reads.
 */
TEST(AttachmentPolicyTest, AStatedPolicyReachesTheFrameValueUnchanged)
{
    auto engine  = intrusive_ptr<RenderEngine>(new RenderEngine());
    auto camera  = vn::make_intrusive<Camera>();
    auto content = vn::test::emptySceneForTest();
    auto target  = colourTarget();

    PassDesc desc  = scenePass(camera, content, target);
    desc.attachments = AttachmentPolicy(vn::Color(1, 2, 3, 255).toLinear(), /*with_depth=*/false);
    desc.attachments->extra_colors = { vn::Color(4, 5, 6, 255).toLinear() };
    desc.attachments->color_ops    = { vn::graphics::AttachmentOps{ vn::graphics::LoadOp::Load, vn::graphics::StoreOp::DontCare } };
    desc.attachments->depth_op     = vn::graphics::AttachmentOps{ vn::graphics::LoadOp::DontCare, vn::graphics::StoreOp::Store };

    const auto pass = vn::test::applyPassForTest(*engine, desc);
    ASSERT_NE(pass, nullptr);

    PassDraw described;
    ASSERT_TRUE(pass->describe(content.get(), described)) << "a Scene pass with content and a camera describes a packet";
    ASSERT_TRUE(described.attachment_policy.has_value()) << "a stated policy is announced";

    const AttachmentPolicy& carried = *described.attachment_policy;
    EXPECT_TRUE(carried.clear_color);
    EXPECT_FALSE(carried.clear_depth);
    EXPECT_EQ(carried.color, vn::Color(1, 2, 3, 255).toLinear());
    ASSERT_EQ(carried.extra_colors.size(), 1u);
    EXPECT_EQ(carried.extra_colors[0], vn::Color(4, 5, 6, 255).toLinear());
    ASSERT_EQ(carried.color_ops.size(), 1u) << "the per-attachment op travels with the policy";
    EXPECT_EQ(carried.color_ops[0].load, vn::graphics::LoadOp::Load);
    EXPECT_EQ(carried.color_ops[0].store, vn::graphics::StoreOp::DontCare);
    ASSERT_TRUE(carried.depth_op.has_value());
    EXPECT_EQ(carried.depth_op->load, vn::graphics::LoadOp::DontCare);

    // The declaration the pass answers is the same value, field for field: one storage, one reader.
    const PassDesc& declaration = pass->declaration();
    ASSERT_TRUE(declaration.attachments.has_value());
    EXPECT_EQ(declaration.attachments->color, carried.color);
    EXPECT_EQ(declaration.attachments->extra_colors.size(), carried.extra_colors.size());
    EXPECT_EQ(declaration.attachments->color_ops.size(), carried.color_ops.size());
}

/*
 * @brief A policy that announces nothing is carried as NO policy, so a backend reads "draws over" one way.
 *
 * `PassDraw::attachment_policy` is an `optional` on purpose: its absence is the statement "this pass says nothing
 * about the attachments". A `drawOver()` policy says exactly the same thing, so it is answered the same way - which
 * is what stops a backend from having to know two spellings of the same permission to load.
 */
TEST(AttachmentPolicyTest, ADrawOverPolicyIsCarriedAsNoPolicyAtAll)
{
    auto engine  = intrusive_ptr<RenderEngine>(new RenderEngine());
    auto camera  = vn::make_intrusive<Camera>();
    auto content = vn::test::emptySceneForTest();
    auto target  = colourTarget();

    PassDesc desc    = scenePass(camera, content, target);
    desc.attachments = AttachmentPolicy::drawOver();

    const auto pass = vn::test::applyPassForTest(*engine, desc);
    ASSERT_NE(pass, nullptr);

    PassDraw described;
    ASSERT_TRUE(pass->describe(content.get(), described));
    EXPECT_FALSE(described.attachment_policy.has_value())
        << "a pass that clears nothing announces nothing, whether it stated that or its kind decided it";
}

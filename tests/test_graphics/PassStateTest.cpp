/**
 * @file
 * @brief The state a pass imposes on its content is ONE value, and it is the value the priority table folds.
 *
 * The declaration used to keep four loose fields (`depth_policy` plus a rasterisation, point-size and line-width
 * override) while the frame carried a `PassRenderState`, and `RenderPass` translated one into the other - two
 * spellings of one fact with an identity-shaped function between them. These cases pin the shape that replaced it:
 * a host writes one `PassRenderState`, the frame carries that same value, and every narrow accessor reads the same
 * home.
 *
 * The load-bearing assertions are the ones a translation could silently get wrong:
 * - every item of a stated value reaches the frame value UNCHANGED, including the item the old spelling could not
 *   state at all (`topology`, whose override the resolution function already folded and no declaration could say);
 * - a pass that states nothing answers the value's defaults, so "says nothing" and "says the default" are one thing;
 * - the topology override is what `resolveRenderState` folds over the DATA's assembly, which is the documented
 *   capability the declaration could not reach before.
 */

#include <vine/Ptr.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/PictureStyle.hpp>
#include <vine/graphics/Sampler.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/graphics/Topology.hpp>


#include <gtest/gtest.h>

#include "PlanTestSupport.hpp"

using namespace vn::graphics;
using vn::sptr;

static_assert(noexcept(DepthRange{} == DepthRange{}));
static_assert(noexcept(DepthState{} == DepthState{}));
static_assert(noexcept(BlendState{} == BlendState{}));
static_assert(noexcept(PolygonOffset{} == PolygonOffset{}));
static_assert(noexcept(RenderState{} == RenderState{}));
static_assert(noexcept(ResolvedRenderState{} == ResolvedRenderState{}));
static_assert(noexcept(Sampler{} == Sampler{}));
static_assert(noexcept(PictureStyle{} == PictureStyle{}));

namespace
{

/// @brief A pass declaration of the ordinary kind (Scene) with the content and camera a describe() needs.
PassDesc scenePass(const sptr<Camera>& camera, const sptr<Scene>& content, const sptr<RenderTarget>& target)
{
    PassDesc desc;
    desc.name    = u8"stated";
    desc.camera  = camera;
    desc.content = content;
    desc.target  = Target::explicitTarget(target);
    return desc;
}

/// @brief A colour target with one colour attachment, so the pass has somewhere to draw.
sptr<RenderTarget> colourTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setSize(64, 36);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    return target;
}

} // namespace

/*
 * @brief The state a host states is the state the frame value CARRIES - every item, not a re-derived subset.
 *
 * The four items the declaration could state reached `PassDraw` through an identity function; the fifth could not be
 * stated at all. One value now travels from the declaration to the recorder, so what a host writes is what a backend
 * folds over each command.
 */
TEST(PassStateTest, AStatedStateReachesTheFrameValueUnchanged)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto camera  = vn::make_shared<Camera>();
    auto content = vn::test::emptySceneForTest();
    auto target  = colourTarget();

    PassDesc desc = scenePass(camera, content, target);
    desc.state.depth       = DepthPolicy::TestOnly;
    desc.state.polygonMode = PolygonMode::Line;
    desc.state.cullMode    = CullMode::Back;
    desc.state.pointSize   = 7.0F;
    desc.state.lineWidth   = 2.5F;
    desc.state.topology    = Topology::Points;

    const auto pass = vn::test::applyPassForTest(engine, desc);
    ASSERT_NE(pass, nullptr);

    // ① the declaration's own value answers every item, so the narrow accessors are views of ONE home.
    EXPECT_EQ(pass->state().depth, DepthPolicy::TestOnly);
    EXPECT_EQ(pass->state().polygonMode, PolygonMode::Line);
    ASSERT_TRUE(pass->state().cullMode.has_value());
    EXPECT_EQ(*pass->state().cullMode, CullMode::Back);
    ASSERT_TRUE(pass->state().pointSize.has_value());
    EXPECT_FLOAT_EQ(*pass->state().pointSize, 7.0F);
    EXPECT_EQ(pass->state().topology, Topology::Points);
    EXPECT_EQ(pass->depthPolicy(), pass->state().depth);
    EXPECT_EQ(pass->polygonModeOverride(), pass->state().polygonMode);
    EXPECT_EQ(pass->pointSizeOverride(), pass->state().pointSize);
    EXPECT_EQ(pass->lineWidthOverride(), pass->state().lineWidth);

    // ② the frame value carries THAT value: nothing is rebuilt on the way in, which is what makes a backend's fold
    // read the host's word rather than the engine's second opinion about it.
    PassDraw described;
    ASSERT_TRUE(pass->describe(content.get(), described)) << "a Scene pass with content and a camera describes a packet";
    EXPECT_EQ(described.state.depth, DepthPolicy::TestOnly);
    EXPECT_EQ(described.state.polygonMode, PolygonMode::Line);
    ASSERT_TRUE(described.state.cullMode.has_value());
    EXPECT_EQ(*described.state.cullMode, CullMode::Back);
    ASSERT_TRUE(described.state.pointSize.has_value());
    EXPECT_FLOAT_EQ(*described.state.pointSize, 7.0F);
    ASSERT_TRUE(described.state.lineWidth.has_value());
    EXPECT_FLOAT_EQ(*described.state.lineWidth, 2.5F);
    ASSERT_TRUE(described.state.topology.has_value()) << "the switch the declaration could not state before";
    EXPECT_EQ(*described.state.topology, Topology::Points);
}

/*
 * @brief A pass that states nothing answers the value's defaults - "says nothing" is not "says zero".
 *
 * The four overrides are `optional` on purpose: unset is "this pass has no opinion", which the resolution function
 * fills from the content. A default-constructed declaration must therefore answer unset overrides and the depth
 * policy the module documents, not a zero size or a disabled test.
 */
TEST(PassStateTest, ADeclarationThatStatesNothingAnswersTheDefaults)
{
    const PassDesc desc;

    EXPECT_EQ(desc.state.depth, DepthPolicy::TestAndWrite);
    EXPECT_FALSE(desc.state.polygonMode.has_value());
    EXPECT_FALSE(desc.state.cullMode.has_value()) << "a pass with no opinion leaves the content's cull mode alone";
    EXPECT_FALSE(desc.state.pointSize.has_value());
    EXPECT_FALSE(desc.state.lineWidth.has_value());
    EXPECT_FALSE(desc.state.topology.has_value()) << "a pass with no opinion leaves the DATA's assembly alone";
}

/*
 * @brief The topology override is the "show me this scene as points" switch, and it wins over the data's assembly.
 *
 * `Topology.hpp` and `StateResolution.hpp` both documented this as a pass decision while no declaration could state
 * it; the resolution function has folded it all along. The case pins the fold at the value level, where the switch
 * is read: the data keeps saying what it is, and the pass reinterprets it for the view.
 */
TEST(PassStateTest, AStatedTopologyOverridesTheDataAssembly)
{
    // The DATA's own word, with no pass opinion: what a geometry declared is what is drawn.
    const ResolvedCommandState untouched = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Triangles);
    EXPECT_EQ(untouched.topology, Topology::Triangles) << "an unstated override is not a reinterpretation";

    // The pass' switch: the same command, drawn as its vertices.
    PassRenderState viewing;
    viewing.topology = Topology::Points;
    const ResolvedCommandState as_points = resolveRenderState(RenderState{}, viewing, Topology::Triangles);
    EXPECT_EQ(as_points.topology, Topology::Points) << "the pass reinterprets every command it draws";
}

/*
 * @brief The pass cull override is a VIEWING SWITCH: set it beats every content-authored word, unset leaves it.
 *
 * It folds at the override end of the priority table (graphics-scene.md 4.1) with the same semantics as the
 * rasterisation and topology switches: a StateNode's setCullMode, a material's two-sided statement (which
 * `DrawItem::applyMaterialSides` resolves into an authored `CullMode::None`) and the engine default are all beaten
 * by a set pass value, and an unset one leaves the content's own word alone.
 */
TEST(PassStateTest, ThePassCullOverrideBeatsContentAndTheDefaultAndUnsetLeavesContent)
{
    // Default: nothing authored, no pass override - no culling (the engine's documented default).
    const ResolvedCommandState defaults = resolveRenderState(RenderState{}, PassRenderState{}, Topology::Triangles);
    EXPECT_EQ(defaults.state.cullMode, CullMode::None);

    // The CONTENT's word passes through when the pass says nothing: a StateNode's authored cull mode ...
    RenderState authored;
    authored.cullMode = CullMode::Front;
    EXPECT_EQ(resolveRenderState(authored, PassRenderState{}, Topology::Triangles).state.cullMode, CullMode::Front)
        << "an unset pass override leaves the content's word";

    // ... and the state a two-sided material resolves to (`DrawItem::applyMaterialSides` is the same authored value).
    RenderState two_sided;
    two_sided.cullMode = CullMode::None;
    EXPECT_EQ(resolveRenderState(two_sided, PassRenderState{}, Topology::Triangles).state.cullMode, CullMode::None);

    // The PASS override wins whichever direction it states - it is the viewport's switch, not a material fact.
    PassRenderState viewing;
    viewing.cullMode = CullMode::Back;
    EXPECT_EQ(resolveRenderState(authored, viewing, Topology::Triangles).state.cullMode, CullMode::Back)
        << "the viewing switch beats a StateNode's cull mode";
    EXPECT_EQ(resolveRenderState(two_sided, viewing, Topology::Triangles).state.cullMode, CullMode::Back)
        << "the viewing switch beats a two-sided material's None";
    EXPECT_EQ(resolveRenderState(RenderState{}, viewing, Topology::Triangles).state.cullMode, CullMode::Back);

    PassRenderState cull_front;
    cull_front.cullMode = CullMode::Front;
    EXPECT_EQ(resolveRenderState(authored, cull_front, Topology::Triangles).state.cullMode, CullMode::Front);
    EXPECT_EQ(resolveRenderState(two_sided, cull_front, Topology::Triangles).state.cullMode, CullMode::Front);
}

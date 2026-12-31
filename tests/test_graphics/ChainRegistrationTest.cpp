#include <vine/Ptr.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/DiagnosticsHandle.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/OutputRegistry.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/PassRegistry.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/Viewport.hpp>
#include <vine/graphics/Scene.hpp>

#include <vine/String.hpp>

#include <gtest/gtest.h>

#include <array>
#include <type_traits>
#include <utility>

#include "PlanTestSupport.hpp"
#include "PassTable.hpp"

using namespace vn::graphics;
using vn::sptr;
using vn::rptr;
using vn::String;

static_assert(!std::is_copy_constructible_v<PassChain>, "a chain owns its rows and its scope: it is not copyable");
static_assert(!std::is_copy_assignable_v<PassChain>, "a chain owns its rows and its scope: it is not copy-assignable");

/*
 * @brief: a take-back RECORDS ITSELF in a list that grows with the owners taken back during one frame, so
 *        it may allocate - and a declaration claiming `noexcept` would turn memory exhaustion into a terminate whose
 *        message names nothing (`G10`). It cannot simply be skipped instead: a dropped take-back leaves the rows of a
 *        dead owner in the table and skips the backend release, which is why the growth is the
 *        stated cost rather than a fixed cap. No test can starve the allocator, so the witness is the declaration
 *        itself - re-adding the claim fails to compile.
 */
static_assert(!noexcept(std::declval<detail::PassTable&>().deferTakeBack(PassScope{})),
              "deferTakeBack records the ask in a growable list: it must not claim noexcept");
static_assert(!noexcept(std::declval<detail::PassTable&>().removePassesOwnedBy(PassScope{}, std::declval<detail::PassTable::PendingEffects&>())),
              "removePassesOwnedBy records a take-back: it must not claim noexcept");

namespace
{

/*
 * @brief A declaration that asks nothing of the device: a scene pass in the HUD stage with no content and no clear.
 *
 * Registration is what these tests are about, so the declaration stays at the minimum the engine accepts - what it
 * becomes is the same node a hand-built pass would be (see RenderEngine::addPassOwnedBy).
 */
PassDesc overlayDeclaration(const char8_t* name)
{
    PassDesc declaration;
    declaration.name          = name;
    declaration.stage         = PassStage::Overlay;
    declaration.kind          = DrawKind::Scene;
    declaration.attachments   = AttachmentPolicy::drawOver();
    return declaration;
}

} // namespace

/*
 * @brief The chain is its own registration scope: what it registered it takes back, and only that.
 *
 * Passes used to live in two places - the engine's slots and a vector on the chain that existed only to be walked
 * again in a destructor - and then in a separate move-only token. The chain now writes itself on the slots it
 * registered: the engine holds each pass once, a named pass is found by its role, and the chain going away IS the
 * unregistration.
 */
TEST(ChainRegistrationTest, AChainTakesBackExactlyThePassesItRegistered)
{
    auto engine = vn::make_shared<RenderEngine>();
    EXPECT_EQ(engine->passCount(), 0u);

    auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    EXPECT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass")));
    EXPECT_TRUE(chain->addOverlay(String(u8"second"), nullptr, overlayDeclaration(u8"second_pass")));
    EXPECT_EQ(engine->passCount(), 0u) << "a declaration registers nothing: the chain commits once (see apply)";
    ASSERT_TRUE(chain->apply().applied());
    EXPECT_EQ(engine->passCount(), 2u) << "the engine holds each pass once, not copied into a second list";
    const sptr<RenderPass> hud = chain->passByRole(String(u8"hud"));
    ASSERT_NE(hud, nullptr);
    EXPECT_NE(chain->passByRole(String(u8"second")), nullptr) << "a named pass comes back by its role";
    EXPECT_NE(chain->passByRole(String(u8"hud")), chain->passByRole(String(u8"second")));
    EXPECT_EQ(chain->passByRole(String(u8"nothing")), nullptr);

    // A pass the host registered itself is not the chain's business, and both live in the one table.
    EXPECT_NE(vn::test::applyPassForTest(engine, overlayDeclaration(u8"outside")), nullptr);
    EXPECT_EQ(engine->passCount(), 3u);

    chain = nullptr;
    EXPECT_EQ(engine->passCount(), 1u) << "the chain went, its passes went with it, the outsider stayed";
}

/*
 * @brief A chain can outlive the engine it registered on: it then answers "nothing" instead of reaching into freed
 * memory, which is the whole reason the engine is held through a weak handle and not a raw pointer.
 */
TEST(ChainRegistrationTest, AChainOutlivingItsEngineAnswersNothing)
{
    sptr<PassChain> survivor;
    {
        auto engine = vn::make_shared<RenderEngine>();
        survivor    = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
        ASSERT_TRUE(survivor->addOverlay(String(u8"doomed"), nullptr, overlayDeclaration(u8"doomed")));
        ASSERT_TRUE(survivor->apply().applied());
        EXPECT_EQ(engine->passCount(), 1u);
    }

    EXPECT_FALSE(survivor->isValid()) << "the engine it registered on is gone";
    EXPECT_EQ(survivor->passByRole(String(u8"doomed")), nullptr);
    EXPECT_TRUE(survivor->addOverlay(String(u8"late"), nullptr, overlayDeclaration(u8"late"))) << "a declaration needs no engine: it is this chain's own row";
    const ChainOutcome gone = survivor->apply();
    EXPECT_FALSE(gone.applied()) << "there is nobody left to register it on";
    EXPECT_TRUE(gone.refused()) << "the answer says why, not only that it did not happen";
    EXPECT_EQ(gone.refusal, PlanRefusal::EngineGone);
}

/*
 * @brief A ROLE names one pass: a second pass under the same role is refused, and re-declaring one NAME replaces it.
 *
 * The role is what passByRole(role), overlayContent(role) and setPassEnabled(role) answer from, so two rows under one role
 * would make every one of them mean "whichever is first" - a chain that silently shows one of two passes. The name is
 * the plan's identity, so a second DECLARATION of one name is an edit, not a second row.
 */
TEST(ChainRegistrationTest, ARoleNamesOnePassAndASecondDeclarationUnderItIsRefused)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    ASSERT_TRUE(chain->addPass(overlayDeclaration(u8"one"), String(u8"layer")));
    EXPECT_TRUE(chain->addPass(overlayDeclaration(u8"one"), String(u8"layer"))) << "the same name is the same row, restated";
    EXPECT_FALSE(chain->addPass(overlayDeclaration(u8""), String(u8"nameless"))) << "a plan identifies a pass by name";

    const std::size_t reported = engine->diagnosticCount();
    EXPECT_FALSE(chain->addPass(overlayDeclaration(u8"two"), String(u8"layer"))) << "a role names one pass";
    EXPECT_EQ(engine->diagnosticCount(), reported + 1u) << "and says so once, naming both passes";

    EXPECT_EQ(chain->passByRole(String(u8"layer")), nullptr) << "a declaration registers nothing before the commit";
    ASSERT_TRUE(chain->apply().applied());
    ASSERT_NE(chain->passByRole(String(u8"layer")), nullptr);
    EXPECT_EQ(chain->passByRole(String(u8"layer"))->name(), String(u8"one")) << "the refused pass did not take the role";
}

/*
 * @brief A refused commit leaves the chain stating the shape the engine holds.
 *
 * `restate` used to write the row and then ask the engine: when the plan was refused the caller was told "nothing
 * happened" while the row carried the change, and a later, unrelated `apply()` (a resize, an overlay edit, the next
 * commit) published it - a boolean whose answer describes the past while the object describes the future. The rows are
 * the shape, so the candidate shape is handed over FIRST and the row is written only when the engine took it.
 */
TEST(ChainRegistrationTest, ARefusedRestateLeavesTheChainStatingWhatTheEngineHolds)
{
    auto engine = vn::make_shared<RenderEngine>();

    // A ROW THE ENGINE WILL NOT TAKE: a transient target that names no identity is the one defect a closed
    // `Target` can still state (see its note), so every commit of the chain's shape is refused until the row is
    // repaired.
    const auto breakTheShape = [](PassChain& chain) {
        PassDesc broken = overlayDeclaration(u8"broken_pass");
        broken.target   = Target::transient(String()); // a transient identity is what the table is keyed by
        EXPECT_TRUE(chain.addPass(broken));
        const ChainOutcome invalid = chain.apply();
        EXPECT_TRUE(invalid.invalid()) << "an invalid target value must be refused";
        EXPECT_FALSE(invalid.problems.empty()) << "and the problem list travels with the answer";
    };
    const auto repairTheShape = [](PassChain& chain) {
        EXPECT_TRUE(chain.addPass(overlayDeclaration(u8"broken_pass")));
        EXPECT_TRUE(chain.apply().applied()) << "the repaired shape is valid";
    };

    // THE SWITCH: `setPassEnabled` is the chain's own caller of restate.
    {
        auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
        ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass")));
        ASSERT_TRUE(chain->apply().applied());
        breakTheShape(*chain);

        EXPECT_FALSE(chain->setPassEnabled(String(u8"hud"), false).applied()) << "the commit was refused";
        EXPECT_TRUE(chain->isPassEnabled(String(u8"hud"))) << "the engine still holds the enabled pass";

        repairTheShape(*chain);
        EXPECT_TRUE(chain->isPassEnabled(String(u8"hud"))) << "a refused switch was published by a later, unrelated apply()";
    }

    // THE MODE: setShadingMode reaches the same path by the other verb, so a leak there is the same defect.
    {
        auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
        ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass")));
        chain->setWindowPass(String(u8"hud_pass"));
        ASSERT_TRUE(chain->apply().applied());
        ASSERT_EQ(chain->passByRole(String(u8"hud"))->declaration().program, nullptr);
        breakTheShape(*chain);

        EXPECT_FALSE(chain->setShadingMode(ShadingMode::Flat).applied()) << "the commit was refused";
        EXPECT_EQ(chain->passByRole(String(u8"hud"))->declaration().program, nullptr) << "the picture pass was not re-programmed";

        repairTheShape(*chain);
        EXPECT_EQ(chain->passByRole(String(u8"hud"))->declaration().program, nullptr) << "a refused mode was published by a later apply()";
    }
}

/*
 * @brief A refused resize leaves this chain's named targets exactly as they were.
 *
 * Sizing the off-screen targets is a visible mutation of the chain, so it must happen only after the engine took the
 * restated shape - otherwise a refused plan left the targets at the new size while the passes kept the old rectangle.
 */
TEST(ChainRegistrationTest, ARefusedResizeLeavesEveryNamedTargetAtItsSize)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    auto target = vn::make_shared<RenderTarget>();
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(64, 48);
    chain->addTarget(String(u8"baked"), target);

    PassDesc broken = overlayDeclaration(u8"hud_pass");
    broken.target   = Target::transient(String()); // an invalid row makes the whole restatement fail
    ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, broken, [](int, int, double) { return Viewport{ 0, 0, 64, 64 }; }));

    const PlanResult resized = chain->resize(800, 600, 2.0);
    EXPECT_TRUE(resized.invalid()) << "the refusal travels as a value, not only as a diagnostic";
    EXPECT_FALSE(resized.problems.empty());
    EXPECT_EQ(target->width(), 64) << "a refused resize must not resize the named targets";
    EXPECT_EQ(target->height(), 48);
}

/*
 * @brief A resize after the engine is gone refuses before running any layout callback.
 *
 * A layout callback mutates the host's own content (a gizmo's framing camera, a readout's size). Those mutations
 * cannot be rolled back when the commit answers EngineGone, so the engine precondition is checked first.
 */
TEST(ChainRegistrationTest, AResizeAfterTheEngineIsGoneRunsNoLayoutCallback)
{
    sptr<PassChain>   chain;
    sptr<RenderTarget> target;
    int               layout_calls = 0;
    {
        auto engine = vn::make_shared<RenderEngine>();
        chain       = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
        target      = vn::make_shared<RenderTarget>();
        target->setSize(64, 48);
        chain->addTarget(String(u8"baked"), target);
        ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass"),
                                      [&layout_calls](int, int, double) {
                                          ++layout_calls;
                                          return Viewport{ 0, 0, 32, 32 };
                                      }));
        ASSERT_TRUE(chain->apply().applied());
    }

    const PlanResult resized = chain->resize(800, 600, 2.0);
    EXPECT_TRUE(resized.refused());
    EXPECT_EQ(resized.refusal, PlanRefusal::EngineGone);
    EXPECT_EQ(layout_calls, 0) << "a refused resize must not run host layout callbacks";
    EXPECT_EQ(target->width(), 64);
    EXPECT_EQ(target->height(), 48);
}

/*
 * @brief ONE COMMIT is why an overlay may read a name a pass declared AFTER it.
 *
 * An overlay is a declaration like every other row (see addOverlay), so the plan it lands in is validated as a whole:
 * naming a picture another row of the same chain publishes is a wire the engine resolves, whatever order the rows were
 * written in. Registering the overlay on the spot - what addOverlay used to do, to answer a node - could only see the
 * rows stated before it, so this case was a refusal.
 */
TEST(ChainRegistrationTest, AnOverlayMayReadANameAPassDeclaredAfterItPublishes)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    PassDesc producer;
    producer.name        = u8"producer";
    producer.stage       = PassStage::Shading;
    producer.kind        = DrawKind::Scene;
    producer.camera      = cam;
    producer.content = content;
    producer.output  = Output::nameOnly(u8"picture");

    PassDesc hud = overlayDeclaration(u8"hud_reading_the_picture");
    hud.camera   = cam;
    hud.inputs   = { ImageInput::byName(String(u8"picture")) };

    ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, hud)) << "the overlay is stated FIRST";
    ASSERT_TRUE(chain->addPass(producer, String(u8"main"))) << "the pass it reads is stated after it";
    EXPECT_TRUE(chain->apply().applied()) << "one plan: the wire resolves because both rows are in it";
}

/*
 * @brief The HUD passes are reached by ROLE, and everything the chain registered leaves with it.
 *
 * The recipe hands over the overlay's content and the label its pass carries, so the chain needs no field per
 * overlay pass - two roles, two passes, one lookup each - and nothing it registered survives it.
 */
TEST(ChainRegistrationTest, TheChainFindsItsHudPassesByRoleAndHandsThemAllBack)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera              = cam;
    options.content             = content;
    options.gizmo.source_camera = cam;
    options.fps.enabled         = true;
    auto chain                  = BuiltinPipeline::build(engine, options);
    ASSERT_NE(chain, nullptr);

    EXPECT_NE(chain->passByRole(BuiltinPipeline::kGizmoRole), nullptr) << "the gizmo pass is registered under its role";
    EXPECT_NE(chain->passByRole(BuiltinPipeline::kStatsRole), nullptr) << "so is the readout";
    EXPECT_NE(chain->passByRole(BuiltinPipeline::kGizmoRole), chain->passByRole(BuiltinPipeline::kStatsRole)) << "the two roles are two passes";

    // The switch reaches the pass the role names, and only that one.
    EXPECT_TRUE(chain->setPassEnabled(BuiltinPipeline::kGizmoRole, false).applied());
    EXPECT_FALSE(chain->isPassEnabled(BuiltinPipeline::kGizmoRole));
    EXPECT_TRUE(chain->isPassEnabled(BuiltinPipeline::kStatsRole)) << "hiding one overlay leaves the other alone";

    chain = nullptr;
    EXPECT_EQ(engine->passCount(), 0u) << "dropping the chain removes every pass it registered";
}

/*
 * @brief A THIRD overlay is a CALL, not a change to the class: the recipe's two go through the same public entry.
 *
 * An overlay is a value - a role, the content that owns its own box, and the layout that re-anchors it - so a host
 * that wants another HUD layer registers one and the chain needs to know nothing about it. The alternative (a field
 * and a resize() branch per overlay) is exactly what a second overlay used to cost.
 */
TEST(ChainRegistrationTest, AHostRegistersAThirdOverlayWithoutTouchingTheChain)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc options;
    options.camera      = cam;
    options.content     = content;
    options.fps.enabled = true; // one overlay the recipe knows; the host's is a second readout
    auto chain          = BuiltinPipeline::build(engine, options);
    ASSERT_NE(chain, nullptr);
    const std::size_t recipe_passes = engine->passCount();

    auto corner = vn::make_shared<FpsOverlay>();
    corner->setSize(80, 24);

    PassDesc hud;
    hud.name          = u8"corner_readout";
    hud.stage         = PassStage::Overlay;
    hud.order         = passStageOrder(PassStage::Overlay) + 50;
    hud.kind          = DrawKind::Scene;
    hud.camera        = sptr<Camera>(corner->camera());
    hud.content       = sptr<Scene>(corner->content());
    hud.viewport      = corner->boxViewport();
    hud.attachments   = AttachmentPolicy::drawOver();

    int                       laid_out_width  = 0;
    int                       laid_out_height = 0;
    double                    laid_out_ratio  = 0.0;
    const bool                declared = chain->addOverlay(String(u8"corner"),
                                                           corner.get(),
                                                           hud,
                                                           [corner, &laid_out_width, &laid_out_height, &laid_out_ratio](int width, int height, double ratio) {
                                                laid_out_width  = width;
                                                laid_out_height = height;
                                                laid_out_ratio  = ratio;
                                                corner->setPixelRatio(ratio);
                                                corner->onSurfaceResized(width, height);
                                                return corner->boxViewport();
                                                           });
    ASSERT_TRUE(declared) << "a host-owned overlay registers through the same entry the recipe uses";
    ASSERT_TRUE(chain->apply().applied()) << "and the same commit: a host layer is one more row of the same plan";
    const sptr<RenderPass> hud_pass = chain->passByRole(String(u8"corner"));
    ASSERT_NE(hud_pass, nullptr);
    EXPECT_EQ(engine->passCount(), recipe_passes + 1) << "one more pass in the SAME table, under its own role";
    EXPECT_EQ(chain->overlayContent(String(u8"corner")), corner.get()) << "the content comes back untyped";

    // The generic switch works on a role the class never heard of, and leaves the recipe's overlay alone.
    EXPECT_TRUE(chain->isPassEnabled(String(u8"corner")));
    EXPECT_TRUE(chain->setPassEnabled(String(u8"corner"), false).applied());
    EXPECT_FALSE(chain->isPassEnabled(String(u8"corner")));
    EXPECT_TRUE(chain->isPassEnabled(BuiltinPipeline::kStatsRole));
    EXPECT_FALSE(chain->setPassEnabled(String(u8"no_such_role"), true).applied()) << "a switch over a role nobody registered says so instead of silently doing nothing";

    // resize() runs every overlay's own layout: the third one is laid out without being named in the chain, and the
    // rectangle the layout ANSWERS is what the pass draws into (the callback never sees the pass).
    chain->resize(800, 600, 2.0);
    EXPECT_EQ(laid_out_width, 800);
    EXPECT_EQ(laid_out_height, 600);
    EXPECT_DOUBLE_EQ(laid_out_ratio, 2.0);
    ASSERT_TRUE(hud_pass->viewport().has_value());
    EXPECT_EQ(hud_pass->viewport()->width, corner->boxViewport().width) << "the layout's answer is the pass' rectangle";
    EXPECT_EQ(hud_pass->viewport()->height, corner->boxViewport().height) << "the layout's answer is the pass' rectangle";

    chain = nullptr;
    EXPECT_EQ(engine->passCount(), 0u) << "the host's overlay left with the same chain";
}

/*
 * @brief The three narrow handles hold `wptr`s: they may outlive the engine and then answer "nothing".
 *
 * A recipe holds the registry and the diagnostic route instead of the engine, so both have to survive the engine
 * being dropped without reaching into freed memory - the same rule the chain itself follows.
 */
TEST(ChainRegistrationTest, TheHandlesOutliveTheirEngineAndThenAnswerNothing)
{
    PassRegistry     registry;
    OutputRegistry   outputs;
    DiagnosticsHandle diagnostics;
    {
        auto engine = vn::make_shared<RenderEngine>();
        registry    = engine->passes(engine);
        outputs     = engine->outputs(engine);
        diagnostics = engine->diagnostics(engine);

        EXPECT_TRUE(registry.isValid());
        EXPECT_TRUE(outputs.isValid());
        EXPECT_TRUE(diagnostics.isValid());
        const Plan plan{ { overlayDeclaration(u8"outside") } };
        const PassScope scope = PassScope::create();
        EXPECT_TRUE(registry.applyPlan(plan, scope, PlanScope::Replace).applied()) << "the same table the engine's own methods read";
        EXPECT_EQ(registry.passCount(), engine->passCount());
    }

    EXPECT_FALSE(registry.isValid()) << "the engine it read is gone";
    EXPECT_FALSE(outputs.isValid());
    EXPECT_FALSE(diagnostics.isValid());
    EXPECT_EQ(registry.passCount(), 0u);
    const PlanResult late = registry.applyPlan(Plan{ { overlayDeclaration(u8"late") } }, PassScope::create(), PlanScope::Replace);
    EXPECT_TRUE(late.refused()) << "there is nobody left to register it on: the apply answers a refusal instead of reaching into freed memory";
    EXPECT_EQ(late.refusal, PlanRefusal::EngineGone);
    EXPECT_TRUE(late.problems.empty()) << "the shape is fine; the engine is gone";
    EXPECT_EQ(outputs.resolve(String(u8"nothing")), nullptr);
    EXPECT_EQ(outputs.transientTarget(String(u8"nothing")), nullptr);
    EXPECT_EQ(outputs.transientTargetCount(), 0u);
    EXPECT_EQ(diagnostics.diagnosticCount(), 0u);
    EXPECT_TRUE(diagnostics.diagnosticsClean());
    diagnostics.reportEngineProblem(DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest, String(u8"dropped with the engine"));
    EXPECT_EQ(diagnostics.diagnosticCount(), 0u) << "a report with no route is a no-op, not a crash";
}

/*
 * @brief A coded report through the handle keeps its code and subject and is counted as the engine's finding.
 */
TEST(ChainRegistrationTest, ACodedDiagnosticReportedThroughTheHandleKeepsItsCodeAndOrigin)
{
    auto engine = vn::make_shared<RenderEngine>();
    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });
    DiagnosticsHandle diagnostics = engine->diagnostics(engine);

    RenderDiagnostic coded;
    coded.origin   = DiagnosticOrigin::Host; // the handle is the engine-side door: the origin is replaced
    coded.severity = DiagnosticSeverity::Warning;
    coded.category = DiagnosticCategory::UnsupportedRequest;
    coded.code     = u8"recipe.option.unsupported";
    coded.subject  = u8"my_overlay";
    coded.message  = u8"the recipe could not express a request";
    diagnostics.reportEngineProblem(coded);

    ASSERT_EQ(reported.size(), 1u);
    EXPECT_EQ(reported.front().code, String(u8"recipe.option.unsupported"));
    EXPECT_EQ(reported.front().subject, String(u8"my_overlay"));
    EXPECT_EQ(reported.front().origin, DiagnosticOrigin::Engine) << "a recipe speaks on the engine's behalf";
    EXPECT_EQ(engine->diagnosticCount(), 1u);
    EXPECT_EQ(engine->diagnosticCount(DiagnosticOrigin::Host), 0u);
}

/*
 * @brief A chain registers through the handle it was given - the engine's own count is that table's count.
 */
TEST(ChainRegistrationTest, AChainRegistersThroughTheHandleItWasGiven)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass")));
    ASSERT_TRUE(chain->apply().applied());
    EXPECT_EQ(engine->passes(engine).passCount(), 1u) << "one table: the handle and the engine answer the same number";
    const sptr<RenderPass> hud = chain->passByRole(String(u8"hud"));
    ASSERT_NE(hud, nullptr);
    EXPECT_EQ(hud->name(), String(u8"hud_pass"));

    chain = nullptr;
    EXPECT_EQ(engine->passes(engine).passCount(), 0u);
    EXPECT_TRUE(engine->passes(engine).isValid()) << "the engine is still there; only the chain went";
}

/*
 * @brief A host composes a chain WITHOUT the recipe, and states which pass is the picture.
 *
 * This is the half C1 exposes: addPass / apply / setWindowPass / setPicturePass are the public verbs a host uses,
 * and they are the whole of what the built-in recipe does on top of the chain. A chain whose picture is baked
 * off-screen presents through a different pass, and a shading mode lands on the picture - not on the copy.
 */
TEST(ChainRegistrationTest, AHostComposesAChainAndStatesItsPicturePass)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto scene  = vn::make_shared<Scene>();
    auto cam    = vn::make_shared<Camera>();

    auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    PassDesc picture;
    picture.name    = u8"picture";
    picture.stage   = PassStage::Shading;
    picture.kind    = DrawKind::Scene;
    picture.camera  = cam;
    picture.content = scene;

    PassDesc present;
    present.name   = u8"present_picture";
    present.stage  = PassStage::Present;
    present.kind   = DrawKind::Scene;
    present.camera = cam;

    chain->addPass(picture, String(BuiltinPipeline::kMainRole));
    chain->addPass(present, String(u8"present"));
    chain->setWindowPass(present.name);
    chain->setPicturePass(picture.name);
    ASSERT_TRUE(chain->apply().applied());

    EXPECT_EQ(chain->presentingPass(), chain->passByRole(String(u8"present")));
    EXPECT_EQ(chain->picturePass(), chain->passByRole(String(BuiltinPipeline::kMainRole)));
    ASSERT_NE(chain->picturePass(), chain->presentingPass()) << "a baked picture presents through a different pass";

    EXPECT_TRUE(chain->setShadingMode(ShadingMode::Unlit).applied());
    ASSERT_NE(chain->picturePass()->program(), nullptr) << "the mode lands on the picture";
    EXPECT_EQ(chain->presentingPass()->program(), nullptr) << "...not on the copy that presents it";
}

/*
 * @brief "This chain draws that content" is a property of EVERY pass, and rebinding states it once.
 *
 * A baked picture draws the content below its presenting pass, so re-binding one pass (the old rule) left the rest on
 * the replaced scene. rebindContent restates every matching declaration in one plan, and a named target is sized by
 * resize() - the two verbs that let a host maintain a chain it composed itself.
 */
TEST(ChainRegistrationTest, RebindContentRenamesEveryPassAndResizeSizesTheNamedTarget)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto cam    = vn::make_shared<Camera>();
    auto first  = vn::make_shared<Scene>();
    auto second = vn::make_shared<Scene>();

    auto chain = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    PassDesc a;
    a.name    = u8"content_a";
    a.stage   = PassStage::Shading;
    a.kind    = DrawKind::Scene;
    a.camera  = cam;
    a.content = first;

    PassDesc b = a;
    b.name    = u8"content_b";
    b.stage   = PassStage::Overlay;

    chain->addPass(a, String(u8"a"));
    chain->addPass(b, String(u8"b"));
    ASSERT_TRUE(chain->apply().applied());
    ASSERT_TRUE(chain->draws(first));

    EXPECT_TRUE(chain->rebindContent(first, second).applied());
    EXPECT_FALSE(chain->draws(first));
    EXPECT_TRUE(chain->draws(second));
    EXPECT_EQ(chain->passByRole(String(u8"a"))->content(), second.get()) << "the presenting-side pass names it";
    EXPECT_EQ(chain->passByRole(String(u8"b"))->content(), second.get()) << "and so does the other one";

    // The target the host registered is the one resize keeps in step, with no field per recipe target.
    auto picture_target = vn::make_shared<RenderTarget>();
    picture_target->setName(u8"picture_target");
    chain->addTarget(String(BuiltinPipeline::kGBufferTarget), picture_target);
    EXPECT_EQ(chain->target(String(BuiltinPipeline::kGBufferTarget)), picture_target.get());
    chain->resize(320, 180, 2.0);
    EXPECT_EQ(picture_target->width(), 640) << "named targets are sized in DEVICE pixels";
    EXPECT_EQ(picture_target->height(), 360);
    EXPECT_EQ(chain->target(String(u8"nothing")), nullptr);
}

/*
 * @brief The recipe's vocabulary is public: roles and target names are how a host addresses what it built.
 *
 * The point of the split is that a host reads the produced chain through constants rather than strings, and that the
 * PICTURE the recipe assembled is reachable without a recipe-shaped accessor on the chain.
 */
TEST(ChainRegistrationTest, TheRecipeIsAddressedByItsOwnConstants)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto content = vn::make_shared<Scene>();
    auto cam     = vn::make_shared<Camera>();

    BuiltinPipelineDesc forward;
    forward.camera  = cam;
    forward.content = content;
    auto chain      = BuiltinPipeline::build(engine, forward);
    ASSERT_NE(chain, nullptr);
    EXPECT_NE(chain->passByRole(String(BuiltinPipeline::kMainRole)), nullptr) << "the forward picture has a name a host can ask for";
    EXPECT_EQ(chain->picturePass(), chain->passByRole(String(BuiltinPipeline::kMainRole))) << "and it is the picture a mode overrides";
    EXPECT_EQ(chain->target(String(BuiltinPipeline::kGBufferTarget)), nullptr) << "a forward picture draws no G-buffer";

    chain = nullptr;

    BuiltinPipelineDesc deferred;
    deferred.camera  = cam;
    deferred.content = content;
    deferred.path    = ShadingPath::Deferred;
    auto deferred_chain = BuiltinPipeline::build(engine, deferred);
    ASSERT_NE(deferred_chain, nullptr);
    EXPECT_NE(deferred_chain->target(String(BuiltinPipeline::kGBufferTarget)), nullptr) << "the deferred picture's output is a named target";
    ASSERT_NE(deferred_chain->picturePass(), nullptr);
    EXPECT_EQ(deferred_chain->setShadingMode(ShadingMode::Unlit).applied(), false) << "a full-screen picture has no geometry to shade";
}


/*
 * @brief One restatement that names a row twice states the SAME last declaration to the plan and to the table.
 *
 * `commit()` builds the plan from the row declarations with the replacement rows applied, then writes the chain's
 * rows from the same replacements. It used to take the FIRST replacement when building the plan and the LAST one
 * when writing the table, so `restyle(style, rows)` with a duplicated name committed one shape to the engine while
 * the chain remembered another - and the next unrelated `apply()` published the difference.
 */
TEST(ChainRegistrationTest, ADuplicateRowInOneRestatementStatesTheLastOneEverywhere)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    ASSERT_TRUE(chain->addOverlay(String(u8"hud"), nullptr, overlayDeclaration(u8"hud_pass")));
    ASSERT_TRUE(chain->addOverlay(String(u8"other"), nullptr, overlayDeclaration(u8"other_pass")));
    chain->setWindowPass(String(u8"hud_pass"));
    ASSERT_TRUE(chain->apply().applied());
    const sptr<RenderPass> other = chain->passByRole(String(u8"other"));
    ASSERT_NE(other, nullptr);
    ASSERT_TRUE(other->isEnabled());

    PassDesc off = other->declaration();
    off.enabled  = false;
    PassDesc on  = other->declaration();
    on.enabled   = true;
    const std::array<PassDesc, 2> rows{ off, on };

    PictureStyle style;
    style.mode = ShadingMode::Lit;
    const ChainOutcome outcome = chain->restyle(style, rows);
    ASSERT_TRUE(outcome.applied());
    EXPECT_TRUE(other->isEnabled()) << "the last statement for a row is what the plan committed";
    EXPECT_TRUE(chain->isPassEnabled(String(u8"other"))) << "and what the chain states afterwards";
}

/*
 * @brief One refused chain commit is ONE message on the engine's route, not two.
 *
 * `PassRegistry::applyPlan` reaches `applyPlan`, whose route reports every refused problem with
 * `engine.compile.plan_refused`. The chain used to translate the same problems into a second report on the same
 * route, so a host saw two diagnostics for one refused row; `ChainOutcome` already carries the engine's problems.
 */
TEST(ChainRegistrationTest, AnInvalidChainCommitIsReportedOnceOnTheOneRoute)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));

    PassDesc broken = overlayDeclaration(u8"broken_pass");
    broken.target   = Target::transient(String());
    ASSERT_TRUE(chain->addPass(broken));

    const std::size_t before = engine->diagnosticCount();
    const ChainOutcome outcome = chain->apply();
    ASSERT_TRUE(outcome.invalid());
    ASSERT_FALSE(outcome.problems.empty());
    EXPECT_EQ(engine->diagnosticCount(), before + outcome.problems.size())
        << "each refused problem is reported once by the engine, not repeated by the chain";
}

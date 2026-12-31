#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Capabilities.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/Plan.hpp>
#include <vine/graphics/PresentTarget.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderDevice.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/WindowPresentTarget.hpp>

#include <vine/Ptr.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "PlanTestSupport.hpp"

using namespace vn::graphics;
using vn::graphics::detail::planCodeText;
using vn::sptr;
using vn::rptr;
using vn::String;

namespace
{

/**
 * @brief A device with no window half: enough to compile a frame, nothing to present.
 *
 * The plan is the ENGINE's, so these cases need a frame to compile and no pixels.
 */
class HeadlessBackend : public RenderBackend {
  public:
    bool initialize() override
    {
        return up = true;
    }

    void shutdown() override
    {
        up = false;
    }

    bool initialized() const noexcept override
    {
        return up;
    }

    RenderFrameExecutor& executor() override
    {
        return *this;
    }

    [[nodiscard]] SurfaceTargetResult createSurfaceTarget(vn::windowing::NativeWindowHandle native_handle) override
    {
        return RenderDevice::createSurfaceTarget(native_handle);
    }

    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        ++frames;
        last = &frame;
        return present_to != nullptr ? present_to->present() : PresentOutcome::Skipped;
    }

    void setRenderTarget(RenderTarget*) override
    {}

    Capabilities capabilities() const noexcept override
    {
        return Capabilities{ .render_targets = true };
    }

    // Counted so a case can prove a REMOVED pass still reached the device (see the take-back cases): the release is
    // the half of a removal that a refusal used to skip in silence.
    void releasePass(rptr<const RenderPass> pass) override
    {
        ++released;
        RenderDevice::releasePass(pass);
    }

    bool                            up       = true;
    int                             frames   = 0;
    int                             released = 0;
    rptr<const FrameDescription> last     = nullptr;
};

/**
 * @brief A headless device whose frame can be held INSIDE the engine half (the busy window).
 *
 * A pass-table change is refused while a frame is being recorded, and that refusal is a precondition rather than a defect
 * of the plan. The gate makes the window deterministic: `waitEntered()` returns once the engine thread is inside the
 * device call, and `release()` lets the frame finish.
 */
class GatedBackend : public HeadlessBackend {
  public:
    void arm()
    {
        const std::lock_guard<std::mutex> lock(gate_);
        armed_    = true;
        released_ = false;
        entered_  = false;
    }

    PresentOutcome executeFrame(const FrameDescription& frame, PresentTarget* present_to = nullptr) override
    {
        {
            std::unique_lock<std::mutex> lock(gate_);
            if (!armed_) {
                return HeadlessBackend::executeFrame(frame, present_to);
            }
            entered_ = true;
            changed_.notify_all();
            changed_.wait(lock, [this] { return released_; });
        }
        return HeadlessBackend::executeFrame(frame, present_to);
    }

    void waitEntered()
    {
        std::unique_lock<std::mutex> lock(gate_);
        changed_.wait(lock, [this] { return entered_; });
    }

    void release()
    {
        const std::lock_guard<std::mutex> lock(gate_);
        released_ = true;
        changed_.notify_all();
    }

  private:
    std::mutex              gate_;
    std::condition_variable changed_;
    bool                    armed_{ false };
    bool                    entered_{ false };
    bool                    released_{ false };
};

/** @brief A scene declaration with a name, a target and an order (the fields a plan diffs on). */
PassDesc namedPass(const char8_t* name, sptr<RenderTarget> target, int order, sptr<Camera> camera)
{
    PassDesc desc;
    desc.name   = name;
    desc.stage  = PassStage::Shading;
    desc.order  = order;
    desc.kind    = DrawKind::Scene;
    desc.camera  = std::move(camera);
    desc.content = vn::test::emptySceneForTest();
    desc.target  = vn::graphics::Target::explicitTarget(std::move(target));
    return desc;
}

/** @brief A fresh colour target of one attachment. */
sptr<RenderTarget> colourTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setSize(64, 64);
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    return target;
}

/** @brief Answers whether @p problems carry @p code. */
bool carries(const std::vector<PlanProblem>& problems, PlanProblemCode code)
{
    for (const PlanProblem& problem : problems) {
        if (problem.code == code) {
            return true;
        }
    }
    return false;
}

/** @brief The names of a plan, in order (what the diff is judged by). */
std::vector<String> namesOf(const Plan& plan)
{
    std::vector<String> names;
    for (const PassDesc& pass : plan.passes) {
        names.push_back(pass.name);
    }
    return names;
}

/** @brief A pass name with a number, so "too many passes" needs no hand-written list. */
String numbered(const char8_t* prefix, std::size_t index)
{
    const std::string digits = std::to_string(index);
    return String(prefix) + String(std::u8string(digits.begin(), digits.end()));
}

} // namespace

/*
 * @brief T7: a pass is added WITHOUT any add call - the shape is one value, applied in one call.
 */
TEST(PlanTest, APassIsAddedWithoutAnyAddCall)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    shape.passes.push_back(namedPass(u8"hud", colourTarget(), 60, camera));

    EXPECT_TRUE(engine->applyPlan(shape).applied()) << "a valid shape is applied and answers no problem";
    EXPECT_EQ(engine->passCount(), 2u);

    engine->frame();

    // The passes RUN: the frame the engine hands the backend is what the declared plan compiled to.
    ASSERT_NE(backend->last, nullptr);
    ASSERT_EQ(backend->last->passes.size(), 2u);
    EXPECT_EQ(backend->last->passes[0].pass->name(), u8"main") << "declaration order decides equal priorities, and 0 runs before 60";
    EXPECT_EQ(backend->last->passes[1].pass->name(), u8"hud");
}

/*
 * @brief The shape read back is the shape that reproduces it: applyPlan(plan()) changes nothing.
 *
 * This is what makes the value usable as a diff input at all - if reading the shape back and re-applying it
 * were not a no-op, every host that round-trips a shape would re-order its frame.
 */
TEST(PlanTest, TheShapeReadBackIsTheShapeThatReproducesIt)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"late", colourTarget(), 20, camera));
    // Declared by STAGE only: the read-back has to state the effective order, or re-applying it would move it.
    PassDesc by_stage = namedPass(u8"early", colourTarget(), 0, camera);
    by_stage.order.reset();
    by_stage.stage = PassStage::Depth;
    shape.passes.push_back(by_stage);
    ASSERT_TRUE(engine->applyPlan(shape).applied());

    const Plan read_back = engine->plan();
    ASSERT_EQ(read_back.passes.size(), 2u);
    EXPECT_EQ(read_back.passes[0].name, u8"early") << "the table is ordered, not declaration-ordered";
    EXPECT_EQ(read_back.passes[0].order.value_or(0), passStageOrder(PassStage::Depth));

    EXPECT_TRUE(engine->applyPlan(read_back).applied());
    EXPECT_EQ(engine->passCount(), 2u);
    EXPECT_EQ(namesOf(engine->plan())[0], u8"early");
}

/*
 * @brief A name that disappears is removed, a name that appears is added: one call, no removePass/addPass.
 */
TEST(PlanTest, ARenamedPassLeavesExactlyTheDeclaredNames)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan first;
    first.passes.push_back(namedPass(u8"a", colourTarget(), 0, camera));
    first.passes.push_back(namedPass(u8"b", colourTarget(), 10, camera));
    ASSERT_TRUE(engine->applyPlan(first).applied());

    Plan second;
    second.passes.push_back(namedPass(u8"b", colourTarget(), 10, camera));
    second.passes.push_back(namedPass(u8"c", colourTarget(), 20, camera));
    EXPECT_TRUE(engine->applyPlan(second).applied());

    const std::vector<String> names = namesOf(engine->plan());
    ASSERT_EQ(names.size(), 2u);
    EXPECT_EQ(names[0], u8"b");
    EXPECT_EQ(names[1], u8"c");
}

/*
 * @brief A SCOPED replace speaks for its own rows: a name it drops leaves the frame, a sibling's row does not (T95).
 *
 * This is the removal half a rebuild needs. A scoped MERGE is an upsert - "not in my plan" there means "not mine" - so
 * a chain whose recipe no longer declares a pass would leave it drawing behind the picture. Replace makes this scope's
 * rows exactly the plan's rows, and it must not reach into anybody else's.
 */
TEST(PlanTest, AScopedReplaceDropsTheRowsItNoLongerStatesAndOnlyThose)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    PassScope mine   = PassScope::create(); // stands in for a chain / a view
    PassScope theirs = PassScope::create(); // stands in for another contributor on the same engine

    Plan first;
    first.passes.push_back(namedPass(u8"a", colourTarget(), 0, camera));
    first.passes.push_back(namedPass(u8"b", colourTarget(), 10, camera));
    ASSERT_TRUE(engine->applyPlan(first, mine, PlanScope::Replace).applied());

    Plan sibling;
    sibling.passes.push_back(namedPass(u8"host", colourTarget(), 20, camera));
    ASSERT_TRUE(engine->applyPlan(sibling, theirs, PlanScope::Merge).applied());

    const sptr<RenderPass> a_before = engine->pass(u8"a");
    ASSERT_NE(a_before, nullptr);

    // A MERGE that omits "b" is an upsert: the row belongs to "not mine", so it stays.
    Plan fewer;
    fewer.passes.push_back(namedPass(u8"a", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(fewer, mine, PlanScope::Merge).applied());
    EXPECT_NE(engine->pass(u8"b"), nullptr) << "a scoped MERGE never speaks for the rows it does not name";

    // THE REPLACE: this scope's rows become the plan's rows.
    ASSERT_TRUE(engine->applyPlan(fewer, mine, PlanScope::Replace).applied());
    EXPECT_EQ(engine->pass(u8"b"), nullptr) << "a row the new shape no longer states leaves the frame";
    EXPECT_EQ(engine->pass(u8"a"), a_before) << "the row it keeps is the same node (the backend state keyed by it survives)";
    EXPECT_NE(engine->pass(u8"host"), nullptr) << "another contributor's row is not this scope's to remove";
}

/*
 * @brief A PassScope is a typed, unique identity; the invalid value is refused instead of silently meaning the whole session.
 */
TEST(PlanTest, APassScopeIsAnIdentityAndAnInvalidScopeIsRefused)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto           camera = vn::make_shared<Camera>();
    const PassScope first  = PassScope::create();
    const PassScope second = PassScope::create();
    ASSERT_TRUE(first.isValid());
    ASSERT_TRUE(second.isValid());
    EXPECT_FALSE(first == second);
    EXPECT_FALSE(PassScope{}.isValid());

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape, first, PlanScope::Merge).applied());
    EXPECT_EQ(engine->planFor(first).passes.size(), 1u);
    EXPECT_TRUE(engine->planFor(second).passes.empty());
    EXPECT_EQ(engine->passFor(u8"main", first), engine->pass(u8"main"));
    EXPECT_EQ(engine->passFor(u8"main", second), nullptr);
    EXPECT_TRUE(engine->planFor(PassScope{}).passes.empty());

    const PlanResult rejected = engine->applyPlan(shape, PassScope{}, PlanScope::Merge);
    EXPECT_TRUE(rejected.refused());
    EXPECT_EQ(rejected.refusal, PlanRefusal::InvalidScope);
    EXPECT_EQ(engine->passCount(), 1u) << "the invalid scope changed nothing";
}

/*
 * @brief A changed target under an UNCHANGED name is an update in place - same node, same backend state.
 *
 * P7's failure mode is the opposite: "same name, different content" read as remove + add, which throws away the
 * pipeline variant and the retained descriptor set every time a host re-states its shape.
 */
TEST(PlanTest, AChangedTargetUpdatesTheSameNodeInPlace)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto first  = colourTarget();
    auto second = colourTarget();

    Plan initial;
    initial.passes.push_back(namedPass(u8"main", first, 0, camera));
    ASSERT_TRUE(engine->applyPlan(initial).applied());

    const rptr<const RenderPass> before = engine->frameTable().passes.at(0).pass;
    ASSERT_NE(before, nullptr);

    Plan restated;
    restated.passes.push_back(namedPass(u8"main", second, 0, camera));
    EXPECT_TRUE(engine->applyPlan(restated).applied());

    const FrameTable after = engine->frameTable();
    ASSERT_EQ(after.passes.size(), 1u);
    EXPECT_EQ(after.passes[0].pass, before) << "the node survives a re-stated declaration";
    EXPECT_EQ(after.passes[0].target, second.get()) << "and it draws into the target the new shape states";
}

/*
 * @brief T30 (1/4): a pass with no name cannot be diffed, so the plan is refused with its own code.
 */
TEST(PlanTest, AnEmptyPassNameIsRefusedWithItsCode)
{
    Plan     shape;
    PassDesc unnamed;
    unnamed.stage = PassStage::Shading;
    shape.passes.push_back(unnamed);

    const std::vector<PlanProblem> problems = validatePlan(shape);
    EXPECT_TRUE(carries(problems, PlanProblemCode::EmptyPassName));
}

/*
 * @brief T30 (2/4): two passes answering one name are refused rather than one silently winning.
 */
TEST(PlanTest, ADuplicateNameIsRefusedWithItsCode)
{
    Plan     shape;
    PassDesc first;
    first.name = u8"main";
    PassDesc second;
    second.name = u8"main";
    shape.passes.push_back(first);
    shape.passes.push_back(second);

    const std::vector<PlanProblem> problems = validatePlan(shape);
    EXPECT_TRUE(carries(problems, PlanProblemCode::DuplicatePassName));
}

/*
 * @brief T30 (3/4): a named input nobody publishes is refused - unless a HOST binding serves it.
 */
TEST(PlanTest, AnUnknownInputIsRefusedWithItsCodeUnlessTheHostServesIt)
{
    PassDesc main;
    main.name   = u8"main";
    main.inputs = { ImageInput::byName(String(u8"composite")) };
    Plan shape;
    shape.passes.push_back(main);

    EXPECT_TRUE(carries(validatePlan(shape), PlanProblemCode::UnknownInput));

    const std::vector<String> host_serves{ String(u8"composite") };
    EXPECT_TRUE(validatePlan(shape, std::span<const String>(host_serves)).empty()) << "a host binding is a served input";
}

/*
 * @brief T30 (4/4a): a cycle is refused with its own code, and a pass reading its own output is NOT one.
 */
TEST(PlanTest, ACycleIsRefusedWithItsCodeAndFeedbackIsNotACycle)
{
    PassDesc a;
    a.name   = u8"a";
    a.output = Output::nameOnly(u8"a-out");
    a.inputs      = { ImageInput::byName(String(u8"b-out")) };
    PassDesc b;
    b.name   = u8"b";
    b.output = Output::nameOnly(u8"b-out");
    b.inputs      = { ImageInput::byName(String(u8"a-out")) };
    Plan cycle;
    cycle.passes.push_back(a);
    cycle.passes.push_back(b);
    EXPECT_TRUE(carries(validatePlan(cycle), PlanProblemCode::DependencyCycle));

    PassDesc feedback;
    feedback.name   = u8"feedback";
    feedback.output = Output::nameOnly(u8"self");
    feedback.inputs      = { ImageInput::byName(String(u8"self")) };
    Plan allowed;
    allowed.passes.push_back(feedback);
    EXPECT_TRUE(validatePlan(allowed).empty()) << "reading what you wrote is the feedback pattern, not a cycle";
}

/*
 * @brief T56: the description spells the WHOLE declaration list, whatever identity each entry names.
 */
TEST(PlanTest, TheDescriptionSpellsEveryDeclaredInput)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(u8"composite");
    auto image = vn::make_shared<ImageRef>(u8"albedo");
    image->bind(target, 1);

    PassDesc pass;
    pass.name   = u8"light";
    pass.inputs = { ImageInput::byTarget(target), ImageInput::byImage(image), ImageInput::byName(String(u8"Host")) };

    const String text = Plan{ { pass } }.describe();
    EXPECT_NE(text.find(u8"inputs=[target:composite, image:albedo#1, name:Host]"), String::npos) << text.as_std_str();
}

/*
 * @brief T30 (4/4b): more passes than kMaxPlanPasses is refused whole, never truncated.
 */
TEST(PlanTest, TooManyPassesIsRefusedWithItsCode)
{
    Plan shape;
    for (std::size_t index = 0; index <= kMaxPlanPasses; ++index) {
        PassDesc pass;
        pass.name = numbered(u8"p", index);
        shape.passes.push_back(pass);
    }

    EXPECT_TRUE(carries(validatePlan(shape), PlanProblemCode::TooManyPasses));
}

/*
 * @brief A refused plan changes NOTHING: the shape is applied whole or not at all.
 */
TEST(PlanTest, ARefusedPlanLeavesTheShapeUntouched)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan good;
    good.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(good).applied());

    Plan bad;
    bad.passes.push_back(namedPass(u8"hud", colourTarget(), 60, camera));
    bad.passes.push_back(namedPass(u8"hud", colourTarget(), 70, camera));
    EXPECT_TRUE(engine->applyPlan(bad).invalid()) << "two rows with one name is a shape defect";

    const std::vector<String> names = namesOf(engine->plan());
    ASSERT_EQ(names.size(), 1u) << "the half-applied shape would be a shape nobody declared";
    EXPECT_EQ(names[0], u8"main");
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u) << "the refusal is said once per call";
}

/*
 * @brief An unnamed pass has no plan spelling: the shape is refused, not guessed at.
 *
 * The plan identifies each pass by its NAME (that is what a diff compares), so an empty name is a shape that cannot
 * be expressed - `EmptyPassName`, with the table untouched. Naming it is the one thing a declaration must state.
 */
TEST(PlanTest, AnUnnamedPassIsNotRoundTrippable)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    PassDesc unnamed;
    unnamed.camera                          = vn::make_shared<Camera>();
    const PlanResult result                 = engine->applyPlan(Plan{ { unnamed } });
    ASSERT_TRUE(result.invalid()) << "a shape that cannot be diffed is refused, not guessed at";
    ASSERT_FALSE(result.problems.empty());
    EXPECT_EQ(result.problems.front().code, PlanProblemCode::EmptyPassName);
    EXPECT_EQ(engine->passCount(), 0u) << "and the refusal changes nothing";

    // A named restatement of the same declaration is the expressible shape.
    unnamed.name = u8"named";
    EXPECT_TRUE(engine->applyPlan(Plan{ { unnamed } }).applied());
    EXPECT_EQ(engine->passCount(), 1u);
    ASSERT_EQ(engine->plan().passes.size(), 1u);
    EXPECT_EQ(engine->plan().passes.front().name, u8"named");
}

/*
 * @brief A field the kind's execution never reads is refused, not silently ignored.
 *
 * A Fullscreen pass draws one program over its resolved inputs and never walks a scene, so a layer mask, a
 * topology override or a cull override would select nothing. Each is refused and nothing of the plan is applied; a
 * field that is ONE value with two readings by kind (`content` for a light set, `program` for a per-command override)
 * is an ordinary declaration.
 */
TEST(PlanTest, AFieldTheKindDoesNotReadIsRefused)
{
    auto engine = vn::make_shared<RenderEngine>();

    // `content` is NOT one of them: a full-screen pass reads it for the scene's LIGHT SET (see FullscreenPass::describe),
    // so a composite pass naming its scene is the ordinary deferred recipe.
    PassDesc fullscreen_with_content;
    fullscreen_with_content.name    = u8"composite";
    fullscreen_with_content.kind    = DrawKind::Fullscreen;
    fullscreen_with_content.camera  = vn::make_shared<Camera>();
    fullscreen_with_content.content = vn::make_shared<Scene>();

    // What the kind really never reads: a layer mask that would select content the full-screen execution never walks.
    PassDesc fullscreen_with_mask = fullscreen_with_content;
    fullscreen_with_mask.layer_mask = 1U;
    PlanResult result               = engine->applyPlan(Plan{ { fullscreen_with_mask } });
    ASSERT_TRUE(result.invalid()) << "a layer mask selects content, and the full-screen execution walks none";
    EXPECT_EQ(result.problems.front().code, PlanProblemCode::FieldUnusedByKind);
    EXPECT_EQ(engine->passCount(), 0u) << "a refused plan applies nothing";

    // A topology override reinterprets the commands a pass draws, and a full-screen pass draws ONE triangle: the
    // switch would select nothing - and it is not harmless, because the effective assembly enters the pipeline key,
    // so the full-screen pipeline would be compiled for a topology its three vertices never form.
    PassDesc fullscreen_with_topology = fullscreen_with_content;
    fullscreen_with_topology.state.topology = Topology::Points;
    result                                  = engine->applyPlan(Plan{ { fullscreen_with_topology } });
    ASSERT_TRUE(result.invalid()) << "a full-screen pass assembles no commands for a topology override to select";
    EXPECT_EQ(result.problems.front().code, PlanProblemCode::FieldUnusedByKind);

    // A cull override is a viewing switch over the faces a pass RASTERISES; a full-screen pass draws one generated
    // triangle whose winding is the backend's, so the override has no authored face to select - and it is not
    // harmless: it can remove the whole picture.
    PassDesc fullscreen_with_cull       = fullscreen_with_content;
    fullscreen_with_cull.state.cullMode = CullMode::Back;
    result                              = engine->applyPlan(Plan{ { fullscreen_with_cull } });
    ASSERT_TRUE(result.invalid()) << "a full-screen pass has no authored face for a cull override to select";
    EXPECT_EQ(result.problems.front().code, PlanProblemCode::FieldUnusedByKind);

    // ...and on the kind that reads it, the same declaration is the expressible shape.
    PassDesc scene_with_topology;
    scene_with_topology.name           = u8"points";
    scene_with_topology.camera         = vn::make_shared<Camera>();
    scene_with_topology.state.topology = Topology::Points;
    EXPECT_TRUE(engine->applyPlan(Plan{ { scene_with_topology } }).applied())
        << "a Scene pass draws the content a topology override reinterprets";

    // The program is ONE field with two readings by kind (PassDesc::program): a Scene pass states the program that
    // overrides every command's own, so it is an ordinary declaration - not a field only the other kind reads.
    PassDesc scene_with_program;
    scene_with_program.name    = u8"main";
    scene_with_program.camera  = vn::make_shared<Camera>();
    scene_with_program.program = vn::make_shared<ShaderProgram>();
    EXPECT_TRUE(engine->applyPlan(Plan{ { scene_with_program } }).applied())
        << "a Scene pass shades its content through the program it names";
}

/*
 * @brief The code SPELLING is part of the contract a log and a test read.
 */
TEST(PlanTest, TheCodeSpellingsAreStable)
{
    EXPECT_EQ(planCodeText(PlanProblemCode::EmptyPassName), u8"empty-pass-name");
    EXPECT_EQ(planCodeText(PlanProblemCode::DuplicatePassName), u8"duplicate-pass-name");
    EXPECT_EQ(planCodeText(PlanProblemCode::InvalidTarget), u8"invalid-target");
    EXPECT_EQ(planCodeText(PlanProblemCode::FieldUnusedByKind), u8"field-unused-by-kind");
    EXPECT_EQ(planCodeText(PlanProblemCode::UnknownInput), u8"unknown-input");
    EXPECT_EQ(planCodeText(PlanProblemCode::DependencyCycle), u8"dependency-cycle");
    EXPECT_EQ(planCodeText(PlanProblemCode::TooManyPasses), u8"too-many-passes");
    EXPECT_EQ(planCodeText(PlanProblemCode::TransientConflict), u8"transient-conflict");
}

/*
 * @brief A frame in flight is a REFUSAL, not a problem with the plan: the shape is not even examined.
 *
 * `SessionBusy` used to live in PlanProblemCode, which made "my plan is malformed" and "try again between frames" one
 * vocabulary. The refused answer carries the reason and an empty problem list, so a host knows to retry the SAME plan.
 */
TEST(PlanTest, ABusyEngineRefusesThePlanInsteadOfBlamingItsShape)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan initial;
    initial.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(initial).applied());

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();

    Plan next;
    next.passes.push_back(namedPass(u8"hud", colourTarget(), 60, camera));
    const PlanResult refused = engine->applyPlan(next);
    EXPECT_TRUE(refused.refused());
    EXPECT_EQ(refused.refusal, PlanRefusal::Busy);
    EXPECT_TRUE(refused.problems.empty()) << "busy is not a shape defect";
    EXPECT_EQ(engine->passCount(), 1u) << "the session keeps the shape the frame is drawing";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1u) << "one report for the episode";

    backend->release();
    ASSERT_TRUE(engine->waitForFrame());
    EXPECT_TRUE(engine->applyPlan(next).applied()) << "the same plan is applicable between frames";
    EXPECT_EQ(engine->passCount(), 1u) << "the whole-session form replaced main with hud";
    EXPECT_NE(engine->pass(String(u8"hud")), nullptr);

    engine->setFrameThreading(FrameThreading::Inline);
}

/*
 * @brief A plan asked to WAIT lands between frames instead of being refused (PlanWait::Wait).
 *
 * The waiting form is for a change that must land, asked from the thread that drives frames: it waits for the frame in
 * flight to be answered and applies the plan in the same critical section (the gate held across the wait), so no
 * timeout can drop the change and no frame can start between the wait and the apply.
 */
TEST(PlanTest, APlanAskedToWaitLandsAfterTheFrameInFlight)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    Plan initial;
    initial.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(initial).applied());

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();

    const std::size_t diagnostics_before = engine->diagnosticCount();
    Plan              next;
    next.passes.push_back(namedPass(u8"hud", colourTarget(), 60, camera));
    std::optional<PlanResult> applied;
    std::atomic<bool> returned{ false };
    std::thread       applier([&] {
        applied = engine->applyPlan(next, PlanWait::Wait);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "a waiting plan does not return while the frame is in flight";
    EXPECT_EQ(engine->passCount(), 1u) << "and the session keeps the shape the frame is drawing meanwhile";

    backend->release();
    applier.join();
    EXPECT_TRUE(returned.load());
    ASSERT_TRUE(applied.has_value());
    EXPECT_TRUE(applied->applied()) << "the waiting plan lands once the frame is answered";
    EXPECT_EQ(engine->passCount(), 1u) << "the whole-session form replaced main with hud";
    EXPECT_NE(engine->pass(String(u8"hud")), nullptr);
    EXPECT_EQ(engine->diagnosticCount(), diagnostics_before) << "a change that waited is nothing to report";

    engine->setFrameThreading(FrameThreading::Inline);
}

/*
 * @brief A waiting plan asked from INSIDE the frame it would edit is refused, and does not deadlock.
 *
 * The wait ends when the frame it waits for does, and a hook or a diagnostic sink runs inside that very frame: waiting
 * there would wait for itself, so the waiting form answers the same refusal the refusing form gives a recording
 * engine (PlanRefusal::Busy, one report per episode).
 */
TEST(PlanTest, APlanAskedToWaitFromInsideTheFrameIsStillRefused)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    // NEVER PUBLISHED, so this frame's compile reports it - from inside itself, which is the hook this case needs.
    auto unpublished = vn::make_shared<Scene>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), unpublished).bound());

    std::optional<PlanResult> from_inside;
    bool                      asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return; // the refusal's own report arrives through the same sink
        }
        asked       = true;
        from_inside = engine->applyPlan(Plan{}, PlanWait::Wait);
    });

    const FrameCallOutcome outcome = engine->frame();
    EXPECT_TRUE(outcome.ran());
    ASSERT_TRUE(asked) << "the case rests on the compile reporting from inside its own build";
    ASSERT_TRUE(from_inside.has_value());
    EXPECT_TRUE(from_inside->refused()) << "a thread cannot wait for the frame it is itself inside";
    EXPECT_EQ(from_inside->refusal, PlanRefusal::Busy);
    EXPECT_EQ(engine->passCount(), 1U) << "the shape the frame was built from is still the shape it has";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1U) << "one report for the episode";
}

/*
 * @brief A chain commit during a frame WAITS for it and applies, rather than being refused.
 *
 * A chain's live edit is one plan scoped to the chain (`PassChain::commit`), and the chain is the UI's picture object:
 * its commits take the waiting gate (PlanWait::Wait), so a frame being answered - a slow one, the heavy first frame of
 * a large model - cannot drop a toggle or a restyle. The wait is the one the next frame takes in FramePump::beginFrame.
 * The one refusal left is a commit asked from the frame's own thread (see
 * PassChainTest.OffscreenToScreenReanchorAnswersTheChainCommit).
 */
TEST(PlanTest, AChainCommitDuringAFrameWaitsForItAndApplies)
{
    auto backend = vn::make_shared<GatedBackend>();
    auto engine  = vn::make_shared<RenderEngine>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto chain  = vn::make_shared<PassChain>(engine->passes(engine), engine->diagnostics(engine));
    ASSERT_TRUE(chain->addPass(namedPass(u8"main", colourTarget(), 0, camera), String(u8"main_role")));
    ASSERT_TRUE(chain->apply().applied());

    engine->setFrameThreading(FrameThreading::EngineThread);
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();

    ChainOutcome      committed{ ChainOutcome::Status::Applied };
    std::atomic<bool> returned{ false };
    std::thread       toggler([&] {
        committed = chain->setPassEnabled(String(u8"main_role"), false);
        returned.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(returned.load()) << "the commit waits for the frame in flight instead of being refused";

    backend->release();
    toggler.join();
    EXPECT_TRUE(returned.load());
    EXPECT_TRUE(committed.applied()) << "the same commit lands between frames";
    EXPECT_TRUE(committed.problems.empty());
    EXPECT_FALSE(chain->isPassEnabled(String(u8"main_role")));
    engine->setFrameThreading(FrameThreading::Inline);
}

/*
 * @brief The read-back is greppable: one line per pass, with the facts a diff turns on.
 */
TEST(PlanTest, TheDescriptionNamesEveryFactADiffTurnsOn)
{
    auto camera = vn::make_shared<Camera>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));

    const String text = shape.describe();
    EXPECT_NE(text.find(u8"main"), String::npos);
    EXPECT_NE(text.find(u8"order=0"), String::npos);
    EXPECT_NE(text.find(u8"target=explicit"), String::npos);
    EXPECT_EQ(Plan{}.describe(), u8"(empty plan)");
}

/**
 * @brief A closed `Target` cannot state two forms, and the one defect it can state is a transient with no identity.
 *
 * `Target` says WHERE a pass draws, and its three factories are the whole way to build one - so "an explicit target
 * beside a transient name" and "an extent on the window" are not values a plan has to refuse, they are spellings that
 * do not compile. That is why this case no longer asserts a two-form refusal: what remains for `validatePlan` to
 * catch is the transient identity being EMPTY, a fact of a `String` rather than of a form (the same emptiness
 * `EmptyPassName` reports for a pass' own name).
 */
TEST(PlanTest, ATransientTargetWithNoIdentityIsRefused)
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(u8"gbuffer");
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    auto image = vn::make_shared<ImageRef>(u8"gbuffer.color");
    image->bind(target, 0);

    PassDesc pass;
    pass.name   = u8"identityless";
    pass.target = Target::transient(String()); // a transient is keyed by its identity: an empty one keys nothing

    const std::vector<PlanProblem> problems = validatePlan(Plan{ { pass } });
    bool                           target_refused = false;
    for (const PlanProblem& problem : problems) {
        target_refused = target_refused || problem.code == PlanProblemCode::InvalidTarget;
    }
    EXPECT_TRUE(target_refused) << "a transient target with no identity was accepted";

    // The consistent spelling is accepted: one transient identity, one fine image claim.
    pass.target = Target::transient(u8"gbuffer");
    pass.output = Output::oneImage(u8"out", image);
    EXPECT_TRUE(validatePlan(Plan{ { pass } }).empty()) << "a consistent Target/Output pair must be a valid plan";
}

/*
 * @brief An explicit form with no target is refused, and is NOT quietly read as the window.
 *
 * A closed `Target` cannot state two forms, so the defects left are missing payloads. This one matters because the
 * repair would be silent and WRONG: a host that looked its bake target up, got nothing, and stated the explicit form
 * anyway must hear `InvalidTarget` - drawing that picture into the surface instead is a declaration inventing a place
 * (`G4`).
 */
TEST(PlanTest, AnExplicitTargetThatNamesNothingIsRefused)
{
    auto camera = vn::make_shared<Camera>();

    PassDesc pass;
    pass.name    = u8"empty_explicit";
    pass.kind    = DrawKind::Scene;
    pass.camera  = camera;
    pass.content = vn::test::emptySceneForTest();
    pass.target  = Target::explicitTarget(nullptr);
    ASSERT_TRUE(pass.target.isExplicit()) << "the factory states the form it was asked for, not the window";

    const std::vector<PlanProblem> problems = validatePlan(Plan{ { pass } });
    bool                           refused  = false;
    for (const PlanProblem& problem : problems) {
        if (problem.code == PlanProblemCode::InvalidTarget) {
            refused = true;
            EXPECT_NE(problem.detail.find(u8"explicit"), String::npos) << "the detail names the form that is missing its payload";
            EXPECT_EQ(problem.detail.find(u8"transient"), String::npos) << "and does not blame a transient identity";
        }
    }
    EXPECT_TRUE(refused) << "an explicit target with no target was accepted";
}

/*
 * @brief The plan reads back the form each pass was declared with - one form each, over two statements.
 *
 * "A plan is a value" only holds if the value a host reads back says what it wrote: a declaration whose form the
 * read-back collapsed (every row answered as the window, or an explicit one answered as transient) would make
 * `applyPlan(plan())` a diff against a shape nobody declared. The second statement is what catches a collapse that
 * only shows up when the type has to be re-read.
 */
TEST(PlanTest, ThePlanReadsBackTheFormEachPassWasDeclaredWith)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera   = vn::make_shared<Camera>();
    auto explicit_target = colourTarget();

    Plan shape;
    {
        PassDesc window_pass;
        window_pass.name    = u8"to_window";
        window_pass.kind    = DrawKind::Scene;
        window_pass.order   = -10;
        window_pass.camera  = camera;
        window_pass.content = vn::test::emptySceneForTest();
        window_pass.target  = Target::window();
        shape.passes.push_back(window_pass);
    }
    shape.passes.push_back(namedPass(u8"to_target", explicit_target, 0, camera));
    {
        PassDesc transient_pass;
        transient_pass.name    = u8"to_transient";
        transient_pass.kind    = DrawKind::Scene;
        transient_pass.order   = 10;
        transient_pass.camera  = camera;
        transient_pass.content = vn::test::emptySceneForTest();
        transient_pass.target  = Target::transient(u8"scratch", TransientShape{}, Extent{ 64, 64 });
        shape.passes.push_back(transient_pass);
    }

    ASSERT_TRUE(engine->applyPlan(shape).applied());

    // The read-back is the ENGINE's order, so each row is found by its name rather than by its declaration index.
    const auto expect_forms = [&explicit_target](const Plan& read_back, const char* when) {
        ASSERT_EQ(read_back.passes.size(), 3u) << when;
        const auto row = [&read_back](const char8_t* name) -> const PassDesc* {
            for (const PassDesc& desc : read_back.passes) {
                if (desc.name == name) {
                    return &desc;
                }
            }
            return nullptr;
        };

        const PassDesc* to_window = row(u8"to_window");
        ASSERT_NE(to_window, nullptr) << when;
        EXPECT_TRUE(to_window->target.isWindow()) << when;

        const PassDesc* to_target = row(u8"to_target");
        ASSERT_NE(to_target, nullptr) << when;
        EXPECT_TRUE(to_target->target.isExplicit()) << when;
        EXPECT_EQ(to_target->target.target(), explicit_target.get()) << when;

        const PassDesc* to_transient = row(u8"to_transient");
        ASSERT_NE(to_transient, nullptr) << when;
        EXPECT_TRUE(to_transient->target.isTransient()) << when;
        EXPECT_EQ(to_transient->target.name(), String(u8"scratch")) << when;
        ASSERT_TRUE(to_transient->target.extent().has_value()) << when;
        EXPECT_EQ(to_transient->target.extent()->width, 64) << when;
        EXPECT_EQ(to_transient->target.extent()->height, 64) << when;
    };

    expect_forms(engine->plan(), "after the first statement");
    // The read-back re-applied is the same shape: no form moved, so the diff is empty and the nodes survive.
    ASSERT_TRUE(engine->applyPlan(engine->plan()).applied());
    expect_forms(engine->plan(), "after re-stating the read-back");
    EXPECT_EQ(engine->passCount(), 3u);
}

/*
 * @brief ONE transient identity is ONE target: a second declaration with another shape (or extent) is refused.
 *
 * `Target` says a transient is "shared with every pass declaring the same identity and shape", and the compile keys its
 * table by identity alone - so two shapes under one name used to REPLACE the row and release the target the first pass
 * still draws into, every frame, with nothing reported. The identity's own definition implies the answer: one plan
 * states one shape per identity, and a contradiction is refused instead of resolved by "the second declaration wins".
 */
TEST(PlanTest, OneTransientIdentityIsOneTargetAndTwoShapesAreRefused)
{
    auto camera = vn::make_shared<Camera>();

    TransientShape rgba8;
    rgba8.colors = { RenderTarget::ColorFormat::RGBA8 };

    PassDesc first;
    first.name    = u8"first";
    first.camera  = camera;
    first.content = vn::test::emptySceneForTest();
    first.target  = Target::transient(u8"temp", rgba8);

    PassDesc second = first;
    second.name     = u8"second";

    // THE SAME SHAPE TWICE IS THE SAME TARGET: the compile shares it, which is what the identity MEANS.
    EXPECT_TRUE(validatePlan(Plan{ { first, second } }).empty()) << "one identity, one shape, two passes: a valid plan";

    // A SECOND SHAPE under one identity is the contradiction: refused, and ONE problem is the whole report.
    TransientShape rgba16f;
    rgba16f.colors  = { RenderTarget::ColorFormat::RGBA16F };
    second.target   = Target::transient(u8"temp", rgba16f);
    const std::vector<PlanProblem> shape_conflict = validatePlan(Plan{ { first, second } });
    ASSERT_EQ(shape_conflict.size(), std::size_t{ 1 }) << "one contradiction, one problem";
    EXPECT_EQ(shape_conflict.front().code, PlanProblemCode::TransientConflict);
    EXPECT_EQ(shape_conflict.front().pass, String(u8"second")) << "the problem names the pass that contradicts";
    EXPECT_NE(shape_conflict.front().detail.find(u8"temp"), String::npos) << "the identity is named";
    EXPECT_NE(shape_conflict.front().detail.find(u8"first"), String::npos) << "and so is the pass it contradicts";
    EXPECT_NE(shape_conflict.front().detail.find(u8"RGBA8"), String::npos) << "the report says which shapes disagree";
    EXPECT_NE(shape_conflict.front().detail.find(u8"RGBA16F"), String::npos);

    // A DIFFERENT EXTENT is the same contradiction: the target's SIZE is part of what it is built at.
    second.target = Target::transient(u8"temp", rgba8, Extent{ 320, 200 });
    first.target  = Target::transient(u8"temp", rgba8, Extent{ 640, 400 });
    EXPECT_TRUE(carries(validatePlan(Plan{ { first, second } }), PlanProblemCode::TransientConflict))
        << "one identity built at two extents cannot be one target";

    // AND TWO IDENTITIES ARE TWO TARGETS: distinct names making distinct claims are not a conflict.
    second.target = Target::transient(u8"other", rgba16f);
    first.target  = Target::transient(u8"temp", rgba8);
    EXPECT_TRUE(validatePlan(Plan{ { first, second } }).empty()) << "two names, two targets: a valid plan";
}

/*
 * @brief A scoped plan cannot contradict a transient another surviving row already declares.
 *
 * A plan is validated on its own rows, but a transient identity is session-wide (the compile keys one table by the
 * identity alone) while a scoped plan only sees the rows it states. A scoped declaration that disagrees with a
 * sibling's shape or extent would replace and release the target the sibling still draws into, every frame - so the
 * apply validates the RESULTING shape: rows the plan removes or replaces are checked by validatePlan, rows that
 * survive beside it are checked here.
 */
TEST(PlanTest, AScopedPlanCannotContradictASurvivingTransientDeclaration)
{
    auto engine = vn::make_shared<RenderEngine>();
    auto camera = vn::make_shared<Camera>();

    TransientShape rgba8;
    rgba8.colors = { RenderTarget::ColorFormat::RGBA8 };

    PassDesc first;
    first.name    = u8"first";
    first.camera  = camera;
    first.content = vn::test::emptySceneForTest();
    first.target  = Target::transient(u8"temp", rgba8);

    PassScope mine   = PassScope::create();
    PassScope theirs = PassScope::create();
    ASSERT_TRUE(engine->applyPlan(Plan{ { first } }, mine, PlanScope::Replace).applied());

    TransientShape rgba16f;
    rgba16f.colors = { RenderTarget::ColorFormat::RGBA16F };
    PassDesc second = first;
    second.name     = u8"second";
    second.target   = Target::transient(u8"temp", rgba16f);

    const PlanResult cross_scope = engine->applyPlan(Plan{ { second } }, theirs, PlanScope::Merge);
    ASSERT_TRUE(cross_scope.invalid()) << "one transient identity across two scopes is still one target";
    ASSERT_EQ(cross_scope.problems.size(), std::size_t{ 1 });
    EXPECT_EQ(cross_scope.problems.front().code, PlanProblemCode::TransientConflict);
    EXPECT_EQ(cross_scope.problems.front().pass, String(u8"second"));
    EXPECT_NE(cross_scope.problems.front().detail.find(u8"temp"), String::npos);
    EXPECT_NE(cross_scope.problems.front().detail.find(u8"first"), String::npos);
    EXPECT_EQ(engine->passCount(), 1u) << "the refused scoped plan changed nothing";

    // The same shape and extent across scopes IS the shared target the identity states.
    second.target = Target::transient(u8"temp", rgba8);
    const PlanResult shared = engine->applyPlan(Plan{ { second } }, theirs, PlanScope::Merge);
    ASSERT_TRUE(shared.applied());
    EXPECT_EQ(engine->passCount(), 2u);

    // A MERGE row that survives beside an addition of its own owner is a survivor too.
    PassDesc third = first;
    third.name     = u8"third";
    third.target   = Target::transient(u8"temp", rgba16f);
    const PlanResult same_scope = engine->applyPlan(Plan{ { third } }, mine, PlanScope::Merge);
    ASSERT_TRUE(same_scope.invalid());
    ASSERT_EQ(same_scope.problems.size(), std::size_t{ 1 });
    EXPECT_EQ(same_scope.problems.front().code, PlanProblemCode::TransientConflict);
    EXPECT_EQ(engine->passCount(), 2u) << "and that refusal changed nothing either";

    // REPLACE of one's own row still has to agree with the surviving sibling.
    PassDesc changed = first;
    changed.target   = Target::transient(u8"temp", rgba16f);
    const PlanResult replace_conflict = engine->applyPlan(Plan{ { changed } }, mine, PlanScope::Replace);
    ASSERT_TRUE(replace_conflict.invalid());
    EXPECT_EQ(replace_conflict.problems.front().code, PlanProblemCode::TransientConflict);
}

/*
 * @brief "Being recorded" starts with the COMPILE, not with the frame thread - and inline there is no frame thread.
 *
 * The gate used to ask the runner, so it was closed only for the engine half: an inline frame never closed it, and a
 * threaded frame's content half did not either. `PassTable::applyPlan` erases and inserts entries, and the compile
 * walks those slots (rows, transients, and the raw `pass` pointers a `FrameDescription` carries into the backend), so
 * a plan that landed there was applied to a table something was already reading - a dangling pass in the frame value
 * and a target released under the recording. The sink below is where such a call really comes from: it is host code
 * invoked from inside `PassTable::compile`, which is the case `EngineNotReadyReason::Reentrant` exists for.
 */
TEST(PlanTest, AFrameRefusesAPlanFromInsideItsOwnCompile)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    // NEVER PUBLISHED, so this frame's compile reports it - from inside itself, which is the hook this case needs.
    auto unpublished = vn::make_shared<Scene>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), unpublished).bound());

    std::optional<PlanResult> from_inside;
    bool                      asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return; // the refusal's own report arrives through the same sink
        }
        asked       = true;
        // THE WORST THING A HOST COULD DO HERE: replace the whole pass table while it is being compiled.
        from_inside = engine->applyPlan(Plan{});
    });

    const FrameCallOutcome outcome = engine->frame();
    EXPECT_TRUE(outcome.ran()) << "inline, the frame is answered before frame() returns";
    ASSERT_TRUE(asked) << "the case rests on the compile reporting from inside its own build";
    ASSERT_TRUE(from_inside.has_value());
    EXPECT_TRUE(from_inside->refused()) << "a plan was APPLIED to the table the compile was walking";
    EXPECT_EQ(from_inside->refusal, PlanRefusal::Busy);
    EXPECT_EQ(engine->passCount(), 1U) << "the shape the frame was built from is still the shape it has";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1U) << "one report for the episode";
    EXPECT_TRUE(engine->applyPlan(Plan{}).applied()) << "and the same plan applies between frames";
}

/*
 * @brief The SECOND door onto a pass' declaration takes the same gate: a content bind is a pass-table change.
 *
 * `applyPlan` refused a change from inside a compile and `bindPassContent` did not, although it rewrites
 * `PassDesc::content` - "the same one storage a plan writes and the compile reads". A host re-binding a pass' scene at
 * the moment a frame was compiled got a silent race where the same host re-stating the plan got a value back: the two doors onto one storage answered the same question differently.
 */
TEST(PlanTest, AFrameRefusesAContentBindFromInsideItsOwnCompile)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    // NEVER PUBLISHED, so this frame's compile reports it - from inside itself, which is the hook this case needs.
    auto bound       = vn::make_shared<Scene>();
    auto replacement = vn::make_shared<Scene>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), bound).bound());

    std::optional<ContentBindOutcome> from_inside;
    bool                              asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return; // the refusal's own report arrives through the same sink
        }
        asked       = true;
        from_inside = engine->bindPassContent(engine->pass(u8"main"), replacement);
    });

    const FrameCallOutcome outcome = engine->frame();
    EXPECT_TRUE(outcome.ran()) << "inline, the frame is answered before frame() returns";
    ASSERT_TRUE(asked) << "the case rests on the compile reporting from inside its own build";
    ASSERT_TRUE(from_inside.has_value());
    EXPECT_TRUE(from_inside->refused()) << "the declaration a compile was walking was rewritten under it";
    EXPECT_EQ(engine->contentOf(engine->pass(u8"main")), bound.get()) << "the frame kept the declaration it was built from";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 1U) << "one report for the episode";

    EXPECT_TRUE(engine->bindPassContent(engine->pass(u8"main"), replacement).bound()) << "and the same bind works between frames";
    EXPECT_EQ(engine->contentOf(engine->pass(u8"main")), replacement.get());
}

/*
 * @brief Two passes publishing one name from different targets: one report, and the last one serves the name.
 *
 * The table now answers "what did this name serve before" from the SAME call that records the new target (see
 * FrameResources::recordPublication) instead of handing out a row reference across its lock - so the collision policy
 * reads its other half from the value, and this case is what proves the report still fires.
 */
TEST(PlanTest, TwoPassesPublishingOneNameAreReportedAndTheLastOneServesIt)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    std::vector<RenderDiagnostic> reported;
    engine->setDiagnosticSink([&reported](const RenderDiagnostic& diagnostic) { reported.push_back(diagnostic); });

    Plan shape;
    PassDesc writer_a = namedPass(u8"writer_a", colourTarget(), 0, camera);
    writer_a.output = Output::nameOnly(u8"SceneColor");
    PassDesc writer_b = namedPass(u8"writer_b", colourTarget(), 10, camera);
    writer_b.output = Output::nameOnly(u8"SceneColor");
    shape.passes.push_back(std::move(writer_a));
    shape.passes.push_back(std::move(writer_b));
    ASSERT_TRUE(engine->applyPlan(shape).applied());

    engine->frame();

    bool collision = false;
    for (const RenderDiagnostic& diagnostic : reported) {
        if (diagnostic.code == u8"engine.compile.duplicate_output") {
            collision = true;
        }
    }
    EXPECT_TRUE(collision) << "two passes serving one name from different targets is one report";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1U) << "and it is said once for the episode";

    // The LATEST publisher serves the name for the rest of the frame (the rule the table states).
    EXPECT_EQ(engine->resolve(u8"SceneColor"), engine->pass(u8"writer_b")->renderTarget());
}

/*
 * @brief A pass' publication is cleared with the pass-table change that removed it.
 *
 * The publication table used to keep a borrowed pointer to the pass, so a host querying resolve() after the pass was
 * removed read through a freed pass. The row is keyed by name now, and a pass-table change clears the last compile's
 * publications before the next frame answers.
 */
TEST(PlanTest, ARemovedPassStopsResolvingItsPublicationBeforeTheNextFrame)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto target = colourTarget();
    Plan shape;
    PassDesc writer = namedPass(u8"writer", target, 0, camera);
    writer.output   = Output::nameOnly(u8"SceneColor");
    shape.passes.push_back(std::move(writer));
    ASSERT_TRUE(engine->applyPlan(shape).applied());

    ASSERT_TRUE(engine->frame().ran());
    EXPECT_EQ(engine->resolve(u8"SceneColor"), target.get()) << "the compiled frame publishes the pass' target";

    ASSERT_TRUE(engine->applyPlan(Plan{}).applied());
    EXPECT_EQ(engine->pass(u8"writer"), nullptr);
    EXPECT_EQ(engine->resolve(u8"SceneColor"), nullptr)
        << "a removed pass' publication cannot outlive the shape that produced it";
}

/*
 * @brief A scoped plan reads a sibling's OUTPUT name, not the sibling pass' own name.
 *
 * Inputs resolve through the publication/output table, so listing a sibling's pass name as external used to let a
 * plan validate an input that could never resolve at run time.
 */
TEST(PlanTest, AScopedPlanReadsASiblingsOutputNameNotItsPassName)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    PassScope sibling  = PassScope::create();
    PassScope consumer = PassScope::create();

    Plan writer;
    PassDesc sibling_pass = namedPass(u8"sibling_writer", colourTarget(), 0, camera);
    sibling_pass.output   = Output::nameOnly(u8"SiblingColor");
    writer.passes.push_back(std::move(sibling_pass));
    ASSERT_TRUE(engine->applyPlan(writer, sibling, PlanScope::Merge).applied());

    Plan by_pass;
    PassDesc reads_pass = namedPass(u8"consumer_by_pass", colourTarget(), 10, camera);
    reads_pass.inputs   = { ImageInput::byName(u8"sibling_writer") };
    by_pass.passes.push_back(std::move(reads_pass));
    const PlanResult refused = engine->applyPlan(by_pass, consumer, PlanScope::Merge);
    EXPECT_TRUE(refused.invalid());
    EXPECT_TRUE(carries(refused.problems, PlanProblemCode::UnknownInput))
        << "a pass' own name is not a served input name";

    Plan by_output;
    PassDesc reads_output = namedPass(u8"consumer_by_output", colourTarget(), 10, camera);
    reads_output.inputs   = { ImageInput::byName(u8"SiblingColor") };
    by_output.passes.push_back(std::move(reads_output));
    EXPECT_TRUE(engine->applyPlan(by_output, consumer, PlanScope::Merge).applied())
        << "a sibling's output name is a valid external input";
    EXPECT_NE(engine->passFor(u8"consumer_by_output", consumer), nullptr);
}

/*
 * @brief A pass that announces NOTHING does not fill the target it names, so its reader is reported.
 *
 * "Who fills this target" has to be one answer: the scheduler orders by it, the produced table resolves a declared
 * input by it, and the wiring check reports a wire nobody serves by it. A declared target is not a written one - a
 * Scene pass with no scene announces nothing at all (see RenderPass::describe) - and the old filler rule ("a pass with
 * a target fills it") silently told a reader it had content, so the wrong picture arrived with no report at all.
 */
TEST(PlanTest, APassThatAnnouncesNothingDoesNotFillItsTarget)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();

    // The declared "writer": a camera and the target, and no content - so it issues nothing at all.
    auto target = colourTarget(); // the test's share: the reader outlives the declaration's own handle on it
    PassDesc silent = namedPass(u8"silent", target, -1, camera);
    silent.content  = nullptr;
    // The reader samples that target.
    PassDesc reader = namedPass(u8"reader", colourTarget(), 10, camera);
    reader.inputs   = { ImageInput::byTarget(target) };
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(silent)), nullptr);
    ASSERT_NE(vn::test::applyPassForTest(engine, std::move(reader)), nullptr);

    engine->frame();

    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1u)
        << "nobody fills the target, so the reader is told once";
    const FrameDescription& frame = engine->frameDescription();
    ASSERT_EQ(frame.passes.size(), 2u);
    ASSERT_EQ(frame.passes[1].inputs.size(), 1u);
    EXPECT_FALSE(frame.passes[1].inputs[0].isProduced()) << "the producer never wrote it, so the input resolved to nothing";

    // The same declaration PLUS content: now it draws, and the wire is served.
    const auto filled = vn::test::updatePassForTest(engine, engine->pass(u8"silent"), [](PassDesc& stated) {
        stated.content = vn::test::emptySceneForTest();
    });
    ASSERT_NE(filled, nullptr);
    engine->frame();

    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::ContentSkipped), 1u) << "one more frame, nothing more to say";
    const FrameDescription& served = engine->frameDescription();
    ASSERT_EQ(served.passes.size(), 2u);
    ASSERT_EQ(served.passes[1].inputs.size(), 1u);
    EXPECT_TRUE(served.passes[1].inputs[0].isProduced()) << "a pass that draws fills the target it draws into";
}

/*
 * @brief A take-back asked from inside a frame is ACCEPTED and lands at the next frame head.
 *
 * The one pass-table change whose caller cannot retry is the take-back (`~PassChain` / `~SceneView`), so it may not be
 * refused: a destructor asks once, and "refused" would mean the rows stay in the frame with a dead owner and the
 * per-pass backend release never runs. It is deferred instead - the row a compile is walking is untouched, the next
 * frame no longer announces it - and `engine.pass.changed_during_frame` is not reported, because its advice ("wait,
 * or change between frames") is exactly what a destructor cannot do.
 */
TEST(PlanTest, ATakeBackAskedInsideAFrameLandsOnTheNextFrame)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    // NEVER PUBLISHED, so this frame's compile reports it - and the sink below runs INSIDE that compile.
    auto scene  = vn::make_shared<Scene>();

    PassScope scope = PassScope::create(); // stands in for the owner a chain / a view passes as "my rows"
    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape, scope, PlanScope::Merge).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), scene).bound());
    ASSERT_EQ(engine->passCount(), 1U);

    std::size_t after_ask = 0;
    bool        asked     = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return; // later reports of the same frame are not this case's business
        }
        asked = true;
        engine->passes(engine).clearOwnedBy(scope);
        after_ask = engine->passCount();
    });

    const FrameCallOutcome outcome = engine->frame();
    EXPECT_TRUE(outcome.ran()) << "inline, the frame is answered before frame() returns";
    ASSERT_TRUE(asked) << "the case rests on the compile reporting from inside its own build";
    EXPECT_EQ(after_ask, 1U) << "the take-back waits: it mutates nothing a compile is walking";
    EXPECT_EQ(engine->diagnosticCount(DiagnosticCategory::PassProtocolViolation), 0U)
        << "an accepted take-back is not the 'wait for the frame' refusal";

    engine->frame(); // the head of this frame is where the waiting rows leave
    EXPECT_EQ(engine->passCount(), 0U);
    EXPECT_EQ(engine->pass(u8"main"), nullptr);
    EXPECT_EQ(backend->released, 1) << "the deferral still runs removePass' backend release";
}

/*
 * @brief A take-back that waited removes only the rows present when it asked - never a row registered afterwards.
 *
 * A scope token can be stated again by a later chain (a rebuild reuses it deliberately), so the deferred request keeps
 * the registration ticket of the instant it was asked; the later row carries a newer ticket and survives the drain.
 */
TEST(PlanTest, ATakeBackThatWaitedLeavesRowsRegisteredAfterTheAskAlone)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto scene  = vn::make_shared<Scene>();

    PassScope scope = PassScope::create();
    Plan first;
    first.passes.push_back(namedPass(u8"left", colourTarget(), 0, camera));
    first.passes.push_back(namedPass(u8"right", colourTarget(), 10, camera));
    ASSERT_TRUE(engine->applyPlan(first, scope, PlanScope::Merge).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"left"), scene).bound());

    bool        asked = false;
    std::size_t seen  = 0;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return;
        }
        asked = true;
        engine->passes(engine).clearOwnedBy(scope);
        seen = engine->passCount();
    });
    engine->frame();
    ASSERT_TRUE(asked);
    ASSERT_EQ(seen, 2U) << "both rows wait";

    // THE ADDRESS IS REUSED: a host that destroys a view and builds the next one may land on the same memory.
    Plan second;
    second.passes.push_back(namedPass(u8"fresh", colourTarget(), 20, camera));
    ASSERT_TRUE(engine->applyPlan(second, scope, PlanScope::Merge).applied());

    engine->frame(); // the head drains what the first owner asked for, and only that
    EXPECT_EQ(engine->pass(u8"left"), nullptr);
    EXPECT_EQ(engine->pass(u8"right"), nullptr);
    EXPECT_NE(engine->pass(u8"fresh"), nullptr) << "a row registered after the ask is the second object's";
    EXPECT_EQ(engine->passCount(), 1U);

    engine->passes(engine).clearOwnedBy(scope); // between frames the same call is immediate
    EXPECT_EQ(engine->passCount(), 0U);
}

/*
 * @brief A take-back still waiting when the engine stops is applied by shutdown, not dropped with the pump.
 *
 * Nothing will compile after `shutdown()`, so a waiting take-back would never land - and the device it should tell
 * about the release is exactly the object the host may destroy next.
 */
TEST(PlanTest, ATakeBackStillWaitingWhenTheEngineStopsIsApplied)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    auto scene  = vn::make_shared<Scene>();

    PassScope scope = PassScope::create();
    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape, scope, PlanScope::Merge).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), scene).bound());

    bool asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return;
        }
        asked = true;
        engine->passes(engine).clearOwnedBy(scope);
    });
    engine->frame();
    ASSERT_TRUE(asked);
    ASSERT_EQ(engine->passCount(), 1U) << "still waiting for a frame head";

    engine->shutdown();
    EXPECT_EQ(engine->passCount(), 0U) << "a take-back never outlives the engine that held it";
    EXPECT_EQ(backend->released, 1);
}

/*
 * @brief Pass-table readers see rows whole while frames compile and plans swap the table.
 *
 * `frameTable` is documented to be readable while a frame is in flight, and `passCount` / `plan` / `pass` are host
 * queries. The compile writes each entry's transient resolution and a deferred take-back erases rows at the compile
 * head; the table lock serialises every reader against those writes and a plan diff against host readers. Under TSan
 * a missing lock here reports the torn vector or pass resolution; without one it can read a freed node.
 */
TEST(PlanTest, ReadersSeeThePassTableWholeWhileFramesCompileAndPlansSwapIt)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera = vn::make_shared<Camera>();
    Plan shape;
    PassDesc transient = namedPass(u8"main", colourTarget(), 0, camera);
    transient.target   = Target::transient(u8"temp");
    shape.passes.push_back(transient);
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_EQ(engine->passCount(), 1u);

    std::atomic<bool> stop{ false };
    std::thread       reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            (void)engine->passCount();
            const Plan plan = engine->plan();
            for (const PassDesc& desc : plan.passes) {
                (void)desc.name;
            }
            const sptr<RenderPass> pass = engine->pass(u8"main");
            (void)engine->passOrder(pass);
            const FrameTable table = engine->frameTable();
            for (const PassRow& row : table.passes) {
                (void)row.name;
                (void)row.record_micros;
            }
        }
    });

    engine->frame();
    for (int round = 0; round < 120; ++round) {
        if ((round % 3) == 0) {
            ASSERT_TRUE(engine->applyPlan(Plan{}).applied());
        }
        else if ((round % 3) == 1) {
            ASSERT_TRUE(engine->applyPlan(shape).applied());
        }
        engine->frame();
    }
    stop.store(true, std::memory_order_release);
    reader.join();
}

/*
 * @brief The shipped host's own order: the view is destroyed while the engine half still answers the frame.
 *
 * In threaded mode `frame()` returns as soon as the job is submitted, and `SurfaceWindow`'s teardown destroys the view
 * immediately before the engine that stops the frame thread - so the take-back lands while `answering_` is true. It must
 * be recorded (not dropped) and applied at the next frame head, which is the same repair the inline case proves from
 * inside the compile.
 */
TEST(PlanTest, ATakeBackWhileAFrameIsAnsweredWaitsForTheNextHead)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<GatedBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());
    engine->setFrameThreading(FrameThreading::EngineThread);

    auto camera = vn::make_shared<Camera>();

    PassScope scope = PassScope::create();
    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape, scope, PlanScope::Merge).applied());
    ASSERT_EQ(engine->passCount(), 1U);

    // THE ENGINE HALF IS HELD INSIDE THE DEVICE CALL: `recording()` is true for the whole time it answers.
    backend->arm();
    ASSERT_TRUE(engine->frame().submitted());
    backend->waitEntered();

    // The host's destructor, mid-answer: it cannot wait and cannot retry, so this is the call that used to be dropped.
    engine->passes(engine).clearOwnedBy(scope);
    EXPECT_EQ(engine->passCount(), 1U) << "the frame being answered keeps the plan it compiled";

    backend->release();
    ASSERT_TRUE(engine->waitForFrame(std::chrono::milliseconds(2000)));
    EXPECT_EQ(engine->passCount(), 1U) << "still waiting: the next frame head is where a take-back lands";

    engine->frame();
    EXPECT_EQ(engine->passCount(), 0U);
    EXPECT_EQ(backend->released, 1) << "the deferred take-back still reached the device";
}

/*
 * @brief A PREPARE compiles too, so it is a build - the interval the runner never described.
 *
 * `prepare()` is not a frame (nothing is answered), which is why it was left outside the old predicate altogether. It
 * walks the same pass table, resolves the same transients and describes the same passes, so the same corrupting change
 * could land in it.
 */
TEST(PlanTest, APrepareRefusesAPlanFromInsideItsOwnCompile)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    auto unpublished = vn::make_shared<Scene>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), unpublished).bound());

    std::optional<PlanResult> from_inside;
    bool                      asked = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        if (asked) {
            return;
        }
        asked       = true;
        from_inside = engine->applyPlan(Plan{});
    });

    const PrepareReport report = engine->prepare();
    EXPECT_NE(report.status, PrepareReport::Status::NotReady) << "the engine was ready to prepare";
    ASSERT_TRUE(asked) << "prepare() compiles, so it reports like a frame does";
    ASSERT_TRUE(from_inside.has_value());
    EXPECT_TRUE(from_inside->refused());
    EXPECT_EQ(from_inside->refusal, PlanRefusal::Busy);
    EXPECT_EQ(engine->passCount(), 1U);
}

/*
 * @brief A plan from ANOTHER thread is refused while the paint thread is inside the compile.
 *
 * The shape is edited by the content side, and an application's content assembly may run on its own pool (the demo's
 * does: "a layout step runs on a resize, and the content assembly runs on a pool"). With the check and the change as two
 * statements, that thread could decide "nothing is recording" and then apply while the compile had begun - which is a
 * data race on the pass table, not merely a wrong picture. The decision and the change are one step now, under the gate
 * the phase flip also takes.
 */
TEST(PlanTest, APlanFromAnotherThreadIsRefusedWhileThisOneCompiles)
{
    auto engine  = vn::make_shared<RenderEngine>();
    auto backend = vn::make_shared<HeadlessBackend>();
    engine->setDevice(backend);
    ASSERT_TRUE(engine->initialize());

    auto camera      = vn::make_shared<Camera>();
    auto unpublished = vn::make_shared<Scene>();

    Plan shape;
    shape.passes.push_back(namedPass(u8"main", colourTarget(), 0, camera));
    ASSERT_TRUE(engine->applyPlan(shape).applied());
    ASSERT_TRUE(engine->bindPassContent(engine->pass(u8"main"), unpublished).bound());

    std::mutex              gate;
    std::condition_variable changed;
    bool                    inside   = false;
    bool                    released = false;
    engine->setDiagnosticSink([&](const RenderDiagnostic&) {
        std::unique_lock<std::mutex> lock(gate);
        if (inside) {
            return; // the refusal's own report (it arrives on the applying thread)
        }
        inside = true;
        changed.notify_all();
        changed.wait(lock, [&] { return released; });
    });

    FrameCallOutcome outcome;
    std::thread      driver([&] { outcome = engine->frame(); });
    {
        std::unique_lock<std::mutex> lock(gate);
        changed.wait(lock, [&] { return inside; });
    }

    // THE OTHER THREAD, WHILE THE COMPILE IS STOPPED INSIDE ITSELF.
    const PlanResult while_building = engine->applyPlan(Plan{});
    EXPECT_TRUE(while_building.refused()) << "a plan landed inside another thread's compile";
    EXPECT_EQ(while_building.refusal, PlanRefusal::Busy);
    EXPECT_EQ(engine->passCount(), 1U);

    {
        const std::lock_guard<std::mutex> lock(gate);
        released = true;
    }
    changed.notify_all();
    driver.join();

    EXPECT_TRUE(outcome.ran());
    EXPECT_EQ(engine->passCount(), 1U) << "the frame kept the shape it was built from";
    EXPECT_TRUE(engine->applyPlan(Plan{}).applied()) << "the same plan applies once the frame is answered";
}

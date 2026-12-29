/**
 * @brief The vk backend's device-free mechanism facts: frame gate, submission timeline, frame timeline, retirement
 *        queue, target plan and the pipeline-key audit table.
 *
 * These units moved into `gfx_backend_vk/internal` (`ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md`):
 * each computes a fact of THIS backend's device state, not of the host model. The cases stay device-free, so the
 * backend's own test binary runs them before it draws anything.
 */

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <vine/backend_vk/internal/DeviceWindows.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/backend_vk/internal/DynamicStateContract.hpp>
#include <vine/backend_vk/internal/FrameClock.hpp>
#include <vine/backend_vk/internal/FrameGate.hpp>
#include <vine/backend_vk/internal/FrameTimeline.hpp>
#include <vine/backend_vk/internal/ReportEpisodes.hpp>
#include <vine/backend_vk/internal/RetirementQueue.hpp>
#include <vine/backend_vk/internal/SampleCounts.hpp>
#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/internal/TargetPlan.hpp>
#include <vine/graphics/RenderState.hpp>
#include <vine/graphics/RenderTarget.hpp>

using vn::backend_vk::SubmissionTimeline;
using vn::backend_vk::FrameGate;
using vn::backend_vk::FrameTimeline;
using vn::backend_vk::FrameToken;
using vn::backend_vk::PipelineKey;
using vn::graphics::RenderTarget;
using vn::backend_vk::RepairReason;
using vn::backend_vk::RetirementQueue;
using vn::backend_vk::TargetAction;
using vn::backend_vk::TargetDecision;
using vn::backend_vk::TargetDesc;
using vn::backend_vk::TargetInstance;

namespace
{

/**
 * @brief One line of the target-plan table.
 */
struct TargetCase {
    const char*  what;
    TargetDesc   current;
    bool         built;
    TargetDesc   wanted;
    TargetAction action;
    RepairReason reason;
};

/**
 * @brief The compatible shape most cases share: one RGBA8 colour attachment, no depth.
 */
vn::backend_vk::RenderPassCompatibility singleColorShape()
{
    vn::backend_vk::RenderPassCompatibility shape;
    shape.color_formats.push_back(vn::graphics::RenderTarget::ColorFormat::RGBA8);
    return shape;
}

/**
 * @brief A shape with a depth attachment, used to move compatibility.
 */
vn::backend_vk::RenderPassCompatibility colorAndDepthShape()
{
    vn::backend_vk::RenderPassCompatibility shape = singleColorShape();
    shape.depth_format                       = vn::graphics::RenderTarget::DepthFormat::D32;
    return shape;
}

} // namespace

TEST(CoreTargetPlanTest, TheActionTableIsDecidedByShapeSizeAndBuildState)
{
    const vn::backend_vk::RenderPassCompatibility single = singleColorShape();
    const vn::backend_vk::RenderPassCompatibility with_d = colorAndDepthShape();

    TargetDesc built_at_512{ 512, 256, single };
    TargetDesc built_at_1024{ 1024, 256, single };

    const std::vector<TargetCase> cases{
        { "same size, same shape",        built_at_512, true,  built_at_512,                   TargetAction::None,          RepairReason::None        },
        { "new extent, same shape",       built_at_512, true,  built_at_1024,                  TargetAction::ResizeInPlace, RepairReason::None        },
        { "new shape at the same size",   built_at_512, true,  TargetDesc{ 512, 256, with_d }, TargetAction::Rebuild,       RepairReason::None        },
        { "new shape AND new extent: compatibility wins",
          built_at_512,
          true,
          TargetDesc{ 1024, 256, with_d },
          TargetAction::Rebuild,
          RepairReason::None },
        { "never built",                  built_at_512, false, built_at_512,                   TargetAction::Rebuild,       RepairReason::None        },
        // A never-built record has no attachments to draw into, so a matching stored description still rebuilds;
        // a shape change on the same record is the same Rebuild answer.
        { "never built, new shape",       built_at_512, false, TargetDesc{ 512, 256, with_d }, TargetAction::Rebuild,       RepairReason::None        },
        { "resized to nothing",           built_at_512, true,  TargetDesc{ 0, 256, single },   TargetAction::Repair,        RepairReason::SizeUnknown },
        { "laid out at zero",             built_at_512, true,  TargetDesc{ 512, 0, single },   TargetAction::Repair,        RepairReason::SizeUnknown },
    };

    for (const TargetCase& test_case : cases) {
        TargetInstance instance;
        instance.desc  = test_case.current;
        instance.built = test_case.built;

        const TargetDecision decision = vn::backend_vk::planTarget(instance, test_case.wanted);
        EXPECT_EQ(static_cast<int>(decision.action), static_cast<int>(test_case.action)) << test_case.what;
        EXPECT_EQ(static_cast<int>(decision.reason), static_cast<int>(test_case.reason)) << test_case.what;
    }
}

TEST(CoreTargetPlanTest, AnUnusableExtentIsDistinguishableFromANeverBuiltTarget)
{
    // "Resized to nothing" is a repair (the target is refused), while "never built" is a rebuild: a record without
    // attachments must not come back as an empty answer just because its stored description matches.
    TargetInstance instance;
    instance.desc  = TargetDesc{ 8, 8, singleColorShape() };
    instance.built = true;

    const TargetDecision unusable = vn::backend_vk::planTarget(instance, TargetDesc{ 0, 0, {} });
    EXPECT_EQ(static_cast<int>(unusable.action), static_cast<int>(TargetAction::Repair));
    EXPECT_EQ(static_cast<int>(unusable.reason), static_cast<int>(RepairReason::SizeUnknown));

    instance.built = false;
    const TargetDecision never_built = vn::backend_vk::planTarget(instance, instance.desc);
    EXPECT_EQ(static_cast<int>(never_built.action), static_cast<int>(TargetAction::Rebuild));
    EXPECT_EQ(static_cast<int>(never_built.reason), static_cast<int>(RepairReason::None));
}

TEST(CoreTargetPlanTest, ADepthPromotionChangeRebuildsTheTarget)
{
    // Test.promoted_depth is a BUILD input beside the shape (see TargetDesc): it decides whether a multisampled target
    // owns a resolve picture and whether a full-screen source binds the depth at all, so a change must rebuild the
    // attachments even when the extent and the format shape are identical. It used to be compared only by
    // TargetDesc::operator== while planTarget looked at `shape` alone, so a promotion change after the first build was
    // silently ignored.
    TargetDesc current{ 256, 128, singleColorShape() };
    current.sampled_depth = true;
    TargetDesc unread     = current;
    unread.sampled_depth  = false;

    TargetInstance instance;
    instance.desc  = current;
    instance.built = true;
    EXPECT_EQ(static_cast<int>(vn::backend_vk::planTarget(instance, unread).action), static_cast<int>(TargetAction::Rebuild));
    EXPECT_EQ(static_cast<int>(vn::backend_vk::planTarget(instance, current).action), static_cast<int>(TargetAction::None));

    instance.desc = unread;
    EXPECT_EQ(static_cast<int>(vn::backend_vk::planTarget(instance, current).action), static_cast<int>(TargetAction::Rebuild));

    // The unusable extent still decides before a promotion change (nothing to rebuild for a 0x0 target).
    EXPECT_EQ(static_cast<int>(vn::backend_vk::planTarget(instance, TargetDesc{ 0, 0, singleColorShape(), true }).reason),
              static_cast<int>(RepairReason::SizeUnknown));
}

TEST(CoreRetirementQueueTest, NothingIsReleasedBeforeTheEvidenceArrives)
{
    SubmissionTimeline submission_timeline;
    RetirementQueue queue(3);
    int             releases = 0;

    const std::uint64_t first = submission_timeline.noteSubmission(); // submission 1 -> retire at 1 + 3 + 1 = 5
    ASSERT_TRUE(queue.retire(submission_timeline, [&releases](const SubmissionTimeline*) { ++releases; }));

    EXPECT_EQ(queue.retirePoint(submission_timeline), 5U);
    EXPECT_EQ(queue.pending(), 1U);

    submission_timeline.noteCompletion(first);
    queue.advance(submission_timeline);
    EXPECT_EQ(releases, 0) << "the slot that recorded it may still be in flight";
    EXPECT_EQ(queue.pending(), 1U);

    // THE WINDOW IS THE SLOT COUNT, so the watermark has to reach 5: four more submissions, proven newest first - and
    // the watermark is only the oldest unproven submission minus one, so proving a later number claims nothing.
    std::array<std::uint64_t, 4> later{};
    for (std::uint64_t& submission : later) {
        submission = submission_timeline.noteSubmission();
    }
    for (auto it = later.rbegin(); it != later.rend(); ++it) {
        submission_timeline.noteCompletion(*it);
        queue.advance(submission_timeline);
        if (std::next(it) != later.rend()) {
            EXPECT_EQ(submission_timeline.completedSubmission(), 1U) << "a later submission completing claimed an earlier one";
            EXPECT_EQ(releases, 0);
        }
    }
    EXPECT_EQ(submission_timeline.completedSubmission(), 5U) << "the oldest unproven submission was the last to be proven";
    EXPECT_EQ(releases, 1);
    EXPECT_EQ(queue.pending(), 0U);
    EXPECT_EQ(queue.released(), 1U);

    // The point of parking instead of idling: this path never stopped the device.
    EXPECT_EQ(queue.deviceWaits(), 0u);
}

TEST(CoreRetirementQueueTest, AReleaseCallbackMayParkSomethingNew)
{
    SubmissionTimeline submission_timeline;
    RetirementQueue queue(1);
    int             releases = 0;

    const std::uint64_t first = submission_timeline.noteSubmission();
    ASSERT_TRUE(queue.retire(submission_timeline, [&](const SubmissionTimeline* at) {
        ++releases;
        // Re-entrant park: the queue compacts before it releases, so this must not corrupt it - and the act is handed
        // the submission timeline precisely so it can ask for another window without taking a lock the caller already holds.
        ASSERT_NE(at, nullptr);
        EXPECT_TRUE(queue.retire(*at, [&releases](const SubmissionTimeline*) { ++releases; }));
    }));

    const std::uint64_t second = submission_timeline.noteSubmission();
    const std::uint64_t third  = submission_timeline.noteSubmission();
    submission_timeline.noteCompletion(first);
    submission_timeline.noteCompletion(second);
    submission_timeline.noteCompletion(third); // the watermark is 3, which is the first park's point (1 + 1 + 1)
    queue.advance(submission_timeline);

    EXPECT_EQ(releases, 1);
    EXPECT_EQ(queue.pending(), 1u); // the new park is dated against the submissions handed over so far
    EXPECT_EQ(queue.deviceWaits(), 0u);
}

TEST(CoreRetirementQueueTest, ATeardownRunsEverythingParkedInOrder)
{
    // THE TEARDOWN VERB (see RetirementQueue::releaseAll): parking exists to wait for the evidence that no submitted
    // frame can still name the object, and a device being torn down has produced that evidence by idling its queue.
    // Without this call every parked object would leak with the session - so the case pins both halves: everything
    // runs, and it runs in the order it was parked (a release may name an object another one is nested inside).
    SubmissionTimeline submission_timeline;
    RetirementQueue queue(1);
    std::vector<int> order;

    (void)submission_timeline.noteSubmission(); // submission 1; nothing is proven, so advance() would release nothing

    ASSERT_TRUE(queue.retire(submission_timeline, [&order](const SubmissionTimeline*) { order.push_back(1); }));
    ASSERT_TRUE(queue.retire(submission_timeline, [&order](const SubmissionTimeline*) { order.push_back(2); }));
    EXPECT_EQ(queue.pending(), 2u);

    queue.advance(submission_timeline);
    EXPECT_TRUE(order.empty()) << "advance() released something the device has not proven yet";

    queue.releaseAll();
    EXPECT_EQ(order, (std::vector<int>{ 1, 2 })) << "the teardown did not run every release in park order";
    EXPECT_EQ(queue.pending(), 0u);
    EXPECT_EQ(queue.released(), 2u) << "the teardown's releases were not counted";
    EXPECT_EQ(queue.deviceWaits(), 0u) << "flushing the queue is not a device idle";
}

TEST(CoreKeysTest, AnExtentIsNotPartOfAPipelineKey)
{
    auto shape = singleColorShape();

    // Two descriptions whose EXTENT differs: a resize. building the identity from the shape alone - and
    // not from the description - is what makes "a resize must not recompile" structural.
    const TargetDesc small{ 256, 256, shape };
    const TargetDesc large{ 2048, 1024, shape };

    PipelineKey a;
    a.compatibility.color_formats = small.shape.color_formats;
    a.compatibility.samples       = small.shape.samples;

    PipelineKey b;
    b.compatibility.color_formats = large.shape.color_formats;
    b.compatibility.samples       = large.shape.samples;

    EXPECT_TRUE(a == b);
    EXPECT_EQ(static_cast<int>(vn::backend_vk::planTarget(TargetInstance{ small, true }, large).action),
              static_cast<int>(TargetAction::ResizeInPlace));
}

TEST(CoreKeysTest, CompatibilityIsPartOfTheKeyWhileLoadOpVariantsAreNot)
{
    PipelineKey a;
    a.compatibility.color_formats.push_back(vn::graphics::RenderTarget::ColorFormat::RGBA8);

    PipelineKey b = a;
    EXPECT_TRUE(a == b);

    // A different attachment format is a different pipeline.
    b.compatibility.color_formats[0] = vn::graphics::RenderTarget::ColorFormat::RGBA16F;
    EXPECT_FALSE(a == b);

    // A clear instead of a load is a different VARIANT of the same pipeline, not a different pipeline: the
    // API's compatibility rule excludes load ops, which is why the bootstrap can swap one in. That is now
    // STRUCTURAL rather than a convention - a load-op variant key is each backend's own type (a D3D12 PSO key,
    // nothing at all on Metal), so it cannot enter `PipelineKey` (backlog T15's landing).
}

TEST(CoreKeysTest, TheAuditTableNamesEveryKeyAndKeepsExtentsOutOfIdentity)
{
    const auto audit = vn::backend_vk::detail::keyAuditTable();
    ASSERT_EQ(audit.size(), 6u);

    const std::vector<std::string> expected_keys{
        "VertexLayoutKey", "RenderPassCompatibility", "PipelineKey", "DynamicState", "InstanceRecord", "TargetDesc.shape",
    };
    for (std::size_t i = 0; i < expected_keys.size(); ++i) {
        EXPECT_EQ(std::string(audit[i].key), expected_keys[i]) << "audit line " << i;
    }

    // The rule the table exists for: no identity key may be described as taking an extent, and the one
    // line that mentions it must be the one that forbids it.
    for (const auto& entry : audit) {
        const std::string allowed{ entry.allowed };
        const bool        mentions_extent = allowed.find("extent") != std::string::npos;
        EXPECT_EQ(mentions_extent, std::string(entry.key) == "TargetDesc.shape") << entry.key;
    }
}

TEST(CoreKeysTest, TheDynamicSnapshotCarriesEveryCommandStateAndNoTopology)
{
    // `DynamicState` IS THE VALUE `recordCallState` CONSUMES, so it must carry the resolved state faithfully: a
    // test-off / write-on depth state survives (the old DepthPolicy projection lost it), and topology is NOT here -
    // it is identity in `PipelineKey`, and no command writes it.
    vn::graphics::ResolvedCommandState resolved;
    resolved.state.depth         = vn::graphics::DepthState{ false, true, vn::graphics::CompareOp::LessEqual };
    resolved.state.cullMode      = vn::graphics::CullMode::Back;
    resolved.state.polygonMode   = vn::graphics::PolygonMode::Line;
    resolved.state.polygonOffset = vn::graphics::PolygonOffset{ 0.25F, 2.0F };
    resolved.state.lineWidth     = 2.5F;
    resolved.state.blend = vn::graphics::BlendState{ true, vn::graphics::BlendFactor::SrcAlpha, vn::graphics::BlendFactor::OneMinusSrcAlpha };
    resolved.topology    = vn::graphics::Topology::Points;

    const vn::backend_vk::DynamicState dynamic = vn::backend_vk::resolveDynamicState(resolved);
    EXPECT_FALSE(dynamic.depth.test);
    EXPECT_TRUE(dynamic.depth.write);
    EXPECT_EQ(dynamic.depth.compare, vn::graphics::CompareOp::LessEqual);
    EXPECT_EQ(dynamic.cull_mode, vn::graphics::CullMode::Back);
    EXPECT_EQ(dynamic.polygon_mode, vn::graphics::PolygonMode::Line);
    EXPECT_FLOAT_EQ(dynamic.polygon_offset.factor, 0.25F);
    EXPECT_FLOAT_EQ(dynamic.polygon_offset.units, 2.0F);
    EXPECT_FLOAT_EQ(dynamic.line_width, 2.5F);
    EXPECT_TRUE(dynamic.blend.enabled);

    const auto audit = vn::backend_vk::detail::keyAuditTable();
    EXPECT_NE(std::string(audit[2].allowed).find("TOPOLOGY"), std::string::npos) << "PipelineKey must name topology";
    EXPECT_EQ(std::string(audit[3].allowed).find("topology"), std::string::npos)
        << "DynamicState must not claim topology: no command writes it";
}

/**
 * @brief The device's completion watermark is the OLDEST UNPROVEN SUBMISSION, and nothing else.
 *
 * This is the rule every deferred destruction on one device rests on (see SubmissionTimeline): a buffer or a
 * pipeline the host replaced may still be named by a submission from ANY driver, so "may it be destroyed" is answered
 * by the queue's own sequence - the same shape D3D12's completed fence value and WebGPU's submission index have.
 */
TEST(CoreSubmissionTimelineTest, TheWatermarkIsTheOldestUnprovenSubmission)
{
    SubmissionTimeline submission_timeline;
    EXPECT_EQ(submission_timeline.completedSubmission(), 0U);

    const auto first  = submission_timeline.noteSubmission();
    const auto second = submission_timeline.noteSubmission();
    const auto third  = submission_timeline.noteSubmission();
    EXPECT_EQ(submission_timeline.submissions(), 3U);
    EXPECT_EQ(submission_timeline.completedSubmission(), 0U);

    submission_timeline.noteCompletion(third);
    EXPECT_EQ(submission_timeline.completedSubmission(), 0U) << "a later submission completing says nothing about the first two";

    submission_timeline.noteCompletion(first);
    EXPECT_EQ(submission_timeline.completedSubmission(), 1U) << "the second is still unproven";

    submission_timeline.noteCompletion(second);
    EXPECT_EQ(submission_timeline.completedSubmission(), 3U) << "nothing unproven is left, so every number handed out is complete";

    // Completion is a fact about the past: a second report - or one for a number nobody handed out - changes nothing.
    submission_timeline.noteCompletion(first);
    submission_timeline.noteCompletion(99U);
    EXPECT_EQ(submission_timeline.completedSubmission(), 3U);
}

/**
 * @brief An IDLE driver stops nothing: the watermark counts the device's submissions, not its drivers' frames.
 *
 * The defect this pins (backlog T61): the watermark used to be a minimum over the drivers' own evidence, so a window
 * that stopped framing kept contributing its last proven frame and no parked release ever ran on a device whose second
 * engine idled. A driver is not a witness of work it never submitted, which is why registration is identity only.
 */
TEST(CoreSubmissionTimelineTest, AnIdleDriverHoldsNothingBack)
{
    SubmissionTimeline submission_timeline;
    const auto  busy = submission_timeline.addDriver();
    const auto  idle = submission_timeline.addDriver();
    EXPECT_EQ(submission_timeline.drivers(), 2U);

    const auto first  = submission_timeline.noteSubmission();
    const auto second = submission_timeline.noteSubmission();
    submission_timeline.noteCompletion(first);
    submission_timeline.noteCompletion(second);
    EXPECT_EQ(submission_timeline.completedSubmission(), 2U) << "a registered driver that framed nothing held the watermark back";

    // The busy driver keeps submitting while the idle one never does; the watermark follows the queue alone.
    const auto third = submission_timeline.noteSubmission();
    submission_timeline.noteCompletion(third);
    EXPECT_EQ(submission_timeline.completedSubmission(), 3U);
    EXPECT_EQ(submission_timeline.drivers(), 2U) << "a driver that is still registered but idle is still registered";

    // Identity: an id is never reused, and removing a driver twice changes nothing.
    submission_timeline.removeDriver(idle);
    EXPECT_EQ(submission_timeline.drivers(), 1U);
    const auto joined = submission_timeline.addDriver();
    EXPECT_GT(joined, idle) << "a removed driver's id was handed out again";
    submission_timeline.removeDriver(busy);
    submission_timeline.removeDriver(idle);
    submission_timeline.removeDriver(idle);
    EXPECT_EQ(submission_timeline.drivers(), 1U);
}

TEST(FrameGateTest, TheOwningThreadIsRefusedInsteadOfWaitingForItself)
{
    // A RE-ENTRY IS THE ONE CASE A MUTEX CANNOT ANSWER: a `FrameUpdate::onFrame()` call (or a diagnostic sink)
    // driving another engine runs on the thread that already holds the gate, so waiting would be the caller waiting for itself. The
    // gate answers an EMPTY lease at once, which the backend turns into one report and `Refused`.
    FrameGate gate;

    const FrameGate::Exclusive outer = gate.enterExclusive();
    ASSERT_TRUE(static_cast<bool>(outer)) << "a free gate refused its first caller";
    EXPECT_TRUE(gate.heldByThisThread());
    EXPECT_FALSE(gate.inSharedEntry()) << "the exclusive side is not the shared one";

    const FrameGate::Exclusive inner = gate.enterExclusive();
    EXPECT_FALSE(static_cast<bool>(inner)) << "the owning thread was let in twice: a re-entry would deadlock";
    EXPECT_TRUE(gate.heldByThisThread()) << "the refused call took the gate away from its holder";
    EXPECT_EQ(gate.counters().acquisitions, 1U) << "a refused re-entry is not an acquisition";
}

TEST(FrameGateTest, ALeaseReleasesTheGateWhenItDies)
{
    // THE LEASE IS THE WHOLE POINT (see FrameGate): a frame has many early returns, and a forgotten `leave()` would
    // deadlock the NEXT frame instead of failing where the mistake is. Releasing is therefore the destructor's job,
    // and this case is what proves the destructor does it.
    FrameGate gate;

    {
        const FrameGate::Exclusive lease = gate.enterExclusive();
        ASSERT_TRUE(static_cast<bool>(lease));
        EXPECT_TRUE(gate.heldByThisThread());
    }
    EXPECT_FALSE(gate.heldByThisThread()) << "the lease died and the gate stayed taken";

    const FrameGate::Exclusive again = gate.enterExclusive();
    EXPECT_TRUE(static_cast<bool>(again)) << "the gate was never released";
}

TEST(FrameGateTest, AnotherThreadEntersOnlyAfterTheLeaseDies)
{
    // THE BLOCKING HALF, and the assertion is ORDERING, not duration: the second thread records that it is about to
    // ask, and the gate must not let it in while the lease lives. The short wait below only gives that thread time to
    // reach `enter()`; a gate that let it through would have recorded `2` already.
    FrameGate gate;
    std::atomic<int> phase{ 0 };

    std::optional<FrameGate::Exclusive> lease = gate.enterExclusive();
    ASSERT_TRUE(lease.has_value());

    std::thread other([&phase, &gate]() {
        phase.store(1); // "I am about to ask for the gate"
        const FrameGate::Exclusive theirs = gate.enterExclusive();
        if (static_cast<bool>(theirs)) {
            phase.store(2);
        }
    });

    while (phase.load() == 0) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(phase.load(), 1) << "a second thread drove a frame while one was held";
    EXPECT_EQ(gate.counters().waits, 1U) << "the blocked entry was not counted as a wait";

    lease.reset(); // the frame is over: the waiting thread may go
    other.join();
    EXPECT_EQ(phase.load(), 2) << "the waiting thread never got in after the lease died";
    EXPECT_EQ(gate.counters().acquisitions, 2U) << "both entries were taken once";

    const FrameGate::Exclusive after = gate.enterExclusive();
    EXPECT_TRUE(static_cast<bool>(after)) << "the gate was not released by the waiting thread's lease";
}

TEST(FrameGateTest, BodiesShareTheGateAndABodyInsideABodyIsRefused)
{
    // THE SHARED SIDE IS WHAT MAKES TWO DRIVERS' FRAMES OVERLAP: a second thread's body enters at once (no wait), and
    // the SAME thread asking again is refused - that is the frame-inside-a-frame case, which would otherwise be a
    // thread waiting for itself.
    FrameGate gate;

    const FrameGate::Shared outer = gate.enterShared();
    ASSERT_TRUE(static_cast<bool>(outer));
    EXPECT_TRUE(gate.inSharedEntry());
    EXPECT_TRUE(gate.heldByThisThread());

    std::atomic<bool> shared_at_once{ false };
    std::thread other([&gate, &shared_at_once]() {
        const FrameGate::Shared theirs = gate.enterShared();
        shared_at_once.store(static_cast<bool>(theirs));
    });
    other.join();
    EXPECT_TRUE(shared_at_once.load()) << "a second body waited for the first: the shared side is not shared";

    const FrameGate::Shared again = gate.enterShared();
    EXPECT_FALSE(static_cast<bool>(again)) << "a body entered itself: two frames would share one driver's machinery";
    EXPECT_TRUE(gate.inSharedEntry()) << "the refused call took the outer body's entry away";
    EXPECT_EQ(gate.counters().waits, 0U) << "no shared entry had to wait";
}

TEST(FrameGateTest, AHostVerbIsRefusedFromInsideABodyAndWaitsForAnotherThreads)
{
    // THE TWO DIRECTIONS THE DEVICE GATE HAS TO ANSWER: a host verb called from a frame body's thread would wait for
    // the frame it is itself inside (refused), and one called while ANOTHER thread's body runs waits and gets in
    // (that wait is the contract). Both are what turns "a sink called back into the device" into a refusal.
    FrameGate gate;

    std::optional<FrameGate::Shared> body = gate.enterShared();
    ASSERT_TRUE(body.has_value());

    const FrameGate::Exclusive from_inside = gate.enterExclusive();
    EXPECT_FALSE(static_cast<bool>(from_inside)) << "a host verb waited for the body it was called from";
    EXPECT_TRUE(gate.inSharedEntry()) << "the refused verb took the body's entry away";

    body.reset();
    const FrameGate::Exclusive from_outside = gate.enterExclusive();
    EXPECT_TRUE(static_cast<bool>(from_outside)) << "the gate stayed taken after the body ended";
}

TEST(FrameGateTest, ANestedGateOnAnotherObjectIsNotARefusal)
{
    // THE NESTING A FRAME REALLY HAS (see FrameGate): one gate's exclusive side around the frame, another gate's
    // shared side for the device. A single per-thread depth would call the inner one a re-entry - which is exactly
    // why the nesting is tracked per gate.
    FrameGate driver;
    FrameGate device;

    const FrameGate::Exclusive frame = driver.enterExclusive();
    ASSERT_TRUE(static_cast<bool>(frame));

    const FrameGate::Shared body = device.enterShared();
    EXPECT_TRUE(static_cast<bool>(body)) << "the device's gate mistook the driver's gate for itself";
    EXPECT_TRUE(driver.heldByThisThread());
    EXPECT_TRUE(device.inSharedEntry());
    EXPECT_FALSE(driver.inSharedEntry()) << "the sides of two gates were mixed up";
}

TEST(CoreTimelineTest, AFrameIsOpenUntilItIsSpent)
{
    FrameTimeline timeline;
    EXPECT_FALSE(timeline.hasOpenFrame());

    const auto token = timeline.begin();
    EXPECT_TRUE(timeline.hasOpenFrame());
    EXPECT_TRUE(timeline.isOpenFrame(token));

    timeline.submitted(token);
    EXPECT_FALSE(timeline.hasOpenFrame());
    EXPECT_FALSE(timeline.isOpenFrame(token));
    EXPECT_FALSE(timeline.isOpenFrame(FrameToken{})) << "an empty token names no frame";
}

TEST(CoreTimelineTest, ASpentTokenDoesNotCloseAnotherFrame)
{
    FrameTimeline timeline;
    const auto    first = timeline.begin();
    timeline.submitted(first);

    const auto second = timeline.begin();
    EXPECT_EQ(second.frame, 2u);

    // A token from the previous frame must not commit - or abandon - the open one.
    timeline.submitted(first);
    EXPECT_TRUE(timeline.hasOpenFrame());
    EXPECT_TRUE(timeline.isOpenFrame(second));
    timeline.abandoned(first);
    EXPECT_TRUE(timeline.hasOpenFrame());
}

TEST(CoreTimelineTest, AnAbandonedFrameSpendsItsNumber)
{
    FrameTimeline timeline;
    const auto    token = timeline.begin();
    timeline.abandoned(token);

    // The frame is over - the next one can be opened - and the token names nothing any more.
    EXPECT_FALSE(timeline.hasOpenFrame());
    EXPECT_FALSE(timeline.isOpenFrame(token));

    // NUMBERS ARE MINTED AT OPENING AND NEVER REUSED (the same rule the residency table's claim tokens follow): a
    // frame that never reached the queue still spent its number. That is what lets two drivers hold open frames at the
    // same time without either one's token naming the other's frame.
    const auto next = timeline.begin();
    EXPECT_NE(next.frame, token.frame);
    EXPECT_GT(next.frame, token.frame);
    timeline.abandoned(next);
    EXPECT_FALSE(timeline.hasOpenFrame());
}

TEST(CoreTimelineTest, TwoDriversMayHoldAFrameOpenAtTheSameTime)
{
    // THE DEVICE TIMELINE WITH TWO FRAME DRIVERS (S6c-2): each driver opens its own frame, and the two are two frames
    // - not one shared token. The old single-slot form handed the second caller the first's token, which made two
    // drivers collapse into one frame number.
    FrameTimeline timeline;
    const auto    first  = timeline.begin();
    const auto    second = timeline.begin();

    EXPECT_NE(first.frame, second.frame);
    EXPECT_TRUE(timeline.hasOpenFrame());
    EXPECT_TRUE(timeline.isOpenFrame(first));
    EXPECT_TRUE(timeline.isOpenFrame(second));
    EXPECT_EQ(timeline.current().frame, second.frame); // the most recently opened one

    // Committing one leaves the other open: a stale token for the *other* open frame is not stale - it is still open.
    timeline.submitted(second);
    EXPECT_TRUE(timeline.isOpenFrame(first));
    EXPECT_FALSE(timeline.isOpenFrame(second));

    timeline.abandoned(first);
    EXPECT_FALSE(timeline.hasOpenFrame());

    // A later frame is minted after both.
    const auto third = timeline.begin();
    EXPECT_GT(third.frame, second.frame);
    timeline.abandoned(third);
}

TEST(CoreTimelineTest, TheParkWindowIsOneMoreThanTheSlotCount)
{
    // Derived, not magic: the slot that could still reference a parked object has been re-recorded - and a re-record
    // waits that slot's fence - by the time the watermark passes the last slot plus one.
    SubmissionTimeline submission_timeline;
    (void)submission_timeline.noteSubmission(); // one submission handed to the queue

    const RetirementQueue single(1);
    EXPECT_EQ(single.retirePoint(submission_timeline), 3U);
    const RetirementQueue triple(3);
    EXPECT_EQ(triple.retirePoint(submission_timeline), 5U);
}

TEST(CoreTimelineTest, APowerOfTwoAboveSixtyFourIsNotASampleCount)
{
    // `StateMapping::sampleCount(128)` maps to the one-sample value, and the power-of-two check alone let a
    // 128-sample target pass as a supported 1-sample target while `desc.samples` still said 128.
    using vn::backend_vk::ensureBuildableSamples;
    EXPECT_FALSE(ensureBuildableSamples(128U, ~0U));
    EXPECT_FALSE(ensureBuildableSamples(256U, ~0U));
    EXPECT_TRUE(ensureBuildableSamples(64U, VK_SAMPLE_COUNT_64_BIT));
    EXPECT_FALSE(ensureBuildableSamples(64U, VK_SAMPLE_COUNT_32_BIT));
    EXPECT_FALSE(ensureBuildableSamples(0U, ~0U));
    EXPECT_FALSE(ensureBuildableSamples(3U, ~0U));
}


TEST(CoreReportEpisodesTest, EveryCauseHasOneEpisodeAndRearmAllCoversTheWholeSet)
{
    // THE DEFECT THE SET REMOVES: an episode table used to be N named fields beside a hand-written rearmAll(), so a
    // cause added without a line in that list compiled, reported once and stayed silent for the session. Count is the
    // sentinel and the walk covers every slot without naming them one by one.
    enum class Cause : std::uint8_t
    {
        First,
        Second,
        Third,
        Count
    };

    vn::backend_vk::ReportEpisodes<Cause> episodes;
    constexpr std::size_t                 kCauses = static_cast<std::size_t>(Cause::Count);
    ASSERT_EQ(kCauses, 3U);

    for (std::size_t index = 0; index < kCauses; ++index) {
        const auto cause = static_cast<Cause>(index);
        EXPECT_TRUE(episodes[cause].shouldReport());
        EXPECT_FALSE(episodes[cause].shouldReport()) << "a second sight of one condition is the same episode";
    }

    episodes.rearmAll();
    for (std::size_t index = 0; index < kCauses; ++index) {
        EXPECT_TRUE(episodes[static_cast<Cause>(index)].shouldReport()) << "rearmAll missed a cause";
    }
}

TEST(CoreReportEpisodesTest, WindowCreationAndWindowEpisodesRearmApart)
{
    // `rearmCreation` ends only the creation causes (a target was handed out); `rearmAll` is the session boundary.
    // The enum split is what keeps the two boundaries from silently covering each other's causes.
    using Reports = vn::backend_vk::DeviceWindows::Reports;
    Reports reports;

    constexpr std::size_t kCreation = static_cast<std::size_t>(Reports::Creation::Count);
    constexpr std::size_t kWindow   = static_cast<std::size_t>(Reports::Window::Count);
    ASSERT_GT(kCreation, 0U);
    ASSERT_GT(kWindow, 0U);

    for (std::size_t index = 0; index < kCreation; ++index) {
        EXPECT_TRUE(reports.creation[static_cast<Reports::Creation>(index)].shouldReport());
    }
    for (std::size_t index = 0; index < kWindow; ++index) {
        EXPECT_TRUE(reports.window[static_cast<Reports::Window>(index)].shouldReport());
    }

    reports.rearmCreation();
    for (std::size_t index = 0; index < kCreation; ++index) {
        EXPECT_TRUE(reports.creation[static_cast<Reports::Creation>(index)].shouldReport())
            << "a handed-out target ends every creation episode";
    }
    for (std::size_t index = 0; index < kWindow; ++index) {
        EXPECT_FALSE(reports.window[static_cast<Reports::Window>(index)].shouldReport())
            << "rearmCreation must not end a window episode";
    }

    reports.rearmAll();
    for (std::size_t index = 0; index < kWindow; ++index) {
        EXPECT_TRUE(reports.window[static_cast<Reports::Window>(index)].shouldReport()) << "rearmAll missed a window cause";
    }
}

TEST(CoreFrameClockTest, CadenceSamplesFirstAndEveryThirtiethFrameAndNoOther)
{
    using vn::backend_vk::FrameClock;
    EXPECT_TRUE(FrameClock::samplesOn(1U));
    EXPECT_FALSE(FrameClock::samplesOn(0U));
    for (std::uint64_t frame = 2U; frame < 31U; ++frame) {
        EXPECT_FALSE(FrameClock::samplesOn(frame)) << frame;
    }
    EXPECT_TRUE(FrameClock::samplesOn(31U));
    EXPECT_FALSE(FrameClock::samplesOn(32U));
    EXPECT_TRUE(FrameClock::samplesOn(61U));
}

TEST(CoreDynamicStateContractTest, OneTableCoversEveryDeclaredStateAndRecorderField)
{
    using vn::backend_vk::DynamicStateContract;
    using vn::backend_vk::DynamicStateField;
    EXPECT_EQ(DynamicStateContract::states().size(), DynamicStateContract::entries().size());
    EXPECT_EQ(DynamicStateContract::states().size(), 12U);
    for (std::size_t index = 0; index < DynamicStateContract::entries().size(); ++index) {
        EXPECT_EQ(DynamicStateContract::entries()[index].state, DynamicStateContract::states()[index]);
        EXPECT_TRUE(DynamicStateContract::covers(DynamicStateContract::entries()[index].field));
    }
    for (std::size_t field = 0; field < DynamicStateContract::kFieldCount; ++field) {
        EXPECT_TRUE(DynamicStateContract::covers(static_cast<DynamicStateField>(field)))
          << "recorder field " << field << " has no declared dynamic state";
    }
    EXPECT_TRUE(DynamicStateContract::covers(DynamicStateField::Raster));
    EXPECT_TRUE(DynamicStateContract::covers(DynamicStateField::Blend));
}

#include "PassTable.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <span>
#include <string>
#include <typeinfo>
#include <vector>

#include <vine/Format.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/ImageRef.hpp>
#include <vine/graphics/PassDesc.hpp>
#include <vine/graphics/Plan.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/Viewport.hpp>

#include "EngineDiagnostics.hpp"
#include "FrameExpand.hpp"
#include "FrameResources.hpp"
#include "PassScheduler.hpp"
#include "PublicationStore.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{

namespace
{

/// @brief The aspect difference between a pass' rectangle and its camera's picture that is rounding, not a mistake.
///
/// A pane's rectangle is the pane's logical size scaled by the pixel ratio, and that conversion truncates (see
/// PixelGeometry.hpp's toDeviceSize), so one aspect can come out a device pixel off - a fraction of a percent on any
/// real pane. A mismatch worth reporting is a different RATIO: 16:9 against 4:3 is a third of a picture, and a
/// shared camera between a pane and a square target is most of one.
constexpr double kAspectTolerance = 0.02;

/**
 * @brief The aspect of the picture an orthographic window projects.
 *
 * A parallel picture's window carries its own aspect and the camera's aspect is not read at all (see Camera), so
 * the rectangle it draws into is measured against the window.
 *
 * @param window Orthographic window to read (see Camera::OrthographicWindow).
 * @return The window's width / height, or 1.0 for a window with no area.
 */
double orthographicAspect(const Camera::OrthographicWindow& window) noexcept
{
    const double height = window.height();
    const double width  = window.width();
    return (height > 0.0 && width > 0.0) ? width / height : 1.0;
}

/**
 * @brief Formats a picture aspect for a report.
 *
 * @param aspect Width / height of the picture.
 * @return The aspect as digits, e.g. "1.78:1".
 */
std::string aspectText(double aspect)
{
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.3g:1", aspect);
    return std::string(buffer);
}

/**
 * @brief Builds one compile problem: a stable code, its class, the sentence and (when there is one) the pass.
 *
 * @details
 * - A COMPILE PROBLEM IS ALWAYS A WARNING with a code: the frame still runs (the pass is skipped), and the code is
 *   what a host matches on (`engine.compile.*`, see scripts/diagnostic_codes.txt).
 * - The SUBJECT is the pass the problem is about, when there is exactly one: that is what lets a host badge the pass
 *   rather than a log line.
 *
 * @param code     Stable identifier of the cause.
 * @param category What it is about.
 * @param message  The sentence (it names its subject too, because that is the problem's identity to the episode rule).
 * @param subject  The pass it is about, or empty when the problem spans several.
 * @return The diagnostic a report would carry.
 */
vn::graphics::RenderDiagnostic compileProblem(const char8_t*                        code,
                                                           const vn::graphics::DiagnosticCategory category,
                                                           vn::String                             message,
                                                           vn::String                             subject)
{
    return detail::engineProblem(code, category, std::move(message), std::move(subject));
}

} // namespace

void PassTable::compile(EngineFrame& frame, RenderBackend* device)
{
    // A TAKE-BACK THAT MET A FRAME LANDS HERE (see deferTakeBack): the engine holds the interval and the previous
    // frame is answered, so this is the first instant the table is nobody's to walk - and draining before
    // compileFrame() means the frame being built no longer announces the entries a dead owner left behind. That
    // drain takes the table lock per removal and runs its end-of-call effects outside the lock.
    applyDeferredTakeBacks(device);
    CompileContext context{ frame, device };
    {
        // TABLE READERS SEE ONE SIDE OF THE COMPILE: every public getter takes the table lock, so the compile walks
        // and updates the same rows a host reads without a tear. The lock covers no host code: retired targets and
        // diagnostic reports leave through the members below and are emitted after the lock is released.
        std::unique_lock<std::mutex> lock(table_mutex_);
        try {
            compileFrame(context);
            pruneDepthViewConflicts();
        }
        catch (...) {
            // A RETIRED TARGET STILL HAS TO BE ANNOUNCED ON THE FAILURE PATH: the lock must be gone first, then the
            // old handles may be released before the exception leaves the compile.
            lock.unlock();
            FrameResources::releaseTargets(context.retired_transients, context.device);
            throw;
        }
        lock.unlock();
    }
    // A RETIRED TARGET IS A DEVICE ANNOUNCEMENT (a callback): tell the backend and let the old handles go only now
    // that the table lock is gone. The compile built the new target under the lock; the old object was never dropped
    // while the table could still hand it out.
    FrameResources::releaseTargets(context.retired_transients, context.device);
    // The problems the compile found are reported once per episode: what the previous compile already found is not
    // said again, and what is gone is forgotten (see reportCompileProblems). Reporting runs no table lock, so a sink
    // may ask the table what it holds while handling the report.
    reportCompileProblems();
}

void PassTable::compileFrame(CompileContext& context)
{
    // THIS IS THE FRAME. Everything the frame needs to know is derived here, from the declarations as they
    // stand right now: which pass runs when (the entry list is already ordered), what each declared input
    // resolves to (what ran BEFORE it - the same rule the runtime used to apply as it went), which transient
    // targets exist, and what is wrong with the set. The tables are reused, so a steady frame allocates
    // nothing beyond what the compile's own bookkeeping already has capacity for.
    compile_problems_.clear();
    compiled_passes_.clear();
    resources_.beginFrame();
    unusable_inputs_this_frame_.clear();
    // A host binding is filled by the HOST: it is there from the start of the frame and no pass owns its
    // hand-off, so it seeds what this frame has already produced (an object-typed input addressing one is
    // answered like one addressing a pass' target).
    resources_.seedFromHostBindings();

    // Transients first: an entry that declares one gets its target before anything reads a target, and one
    // nobody declares this frame is let go of.
    resources_.beginTransientCompile();
    for (Entry& entry : entries_) {
        if (entry.pass != nullptr && entry.pass->declaration().target.isTransient()) {
            resolveTransientTarget(entry, context);
        }
        else {
            // INVARIANT: Entry::transient is non-null only while the declaration IS transient. A declaration that
            // moved away drops its resolved handle here too, so the entry never keeps a retired target alive or
            // confuses removePass() about what the engine owns.
            entry.transient.reset();
        }
    }
    std::vector<sptr<RenderTarget>> retired = resources_.retireUndeclared();
    context.retired_transients.insert(context.retired_transients.end(),
                                      std::make_move_iterator(retired.begin()),
                                      std::make_move_iterator(retired.end()));

    // The structural checks read DECLARATIONS only, so they run before anything is resolved: a wire the check
    // already spoke about is one problem, and the resolution below stays quiet about it (see unusableInputReported).
    collectWiringProblems();

    compiled_passes_.reserve(entries_.size());
    // THE FRAME'S COST TABLE, reset to one zeroed entry per registered pass: the costs belong to THIS frame, and a pass
    // that does not run in it (disabled, or dropped by a cycle) stays at 0 without a second walk over the entries. The
    // token is the ENTRY'S REGISTRATION TICKET, not the node's address: a plan change retires and replaces entries, and
    // the allocator hands the removed node's block to its replacement (see detail::PassCost).
    context.frame.pass_costs.assign(entries_.size(), PassCost{});
    for (std::size_t index = 0; index < entries_.size(); ++index) {
        Entry& entry                       = entries_[index];
        context.frame.pass_costs[index].ticket = entry.ticket;
        CompiledPass compiled;
        compiled.pass    = entry.pass.get();
        compiled.content = entry.pass != nullptr ? entry.pass->content() : nullptr;
        compiled.order   = entry.order;
        compiled_passes_.push_back(std::move(compiled));
    }

    // THE ONE SCHEDULER: what a pass READS decides when it may run, and the announced order only breaks ties. A
    // producer announced AFTER its consumer is therefore ordinary, not a wiring mistake - the resolution below
    // walks the run order, so the consumer sees it. A cyclic component is left out of the run order and reported.
    schedulePasses();

    for (const std::uint32_t index : run_order_) {
        CompiledPass&     compiled = compiled_passes_[index];
        RenderPass* const pass     = compiled.pass;
        if (pass == nullptr) {
            continue; // excluded by the scheduler (disabled or cyclic); buildFrameValue never sees it
        }
        // What this pass reads: everything that RUNS before it, which is now the scheduled order and no longer
        // "whatever happened to be registered earlier".
        resolvePassInputs(pass, compiled.inputs);
        // What it publishes: the name serves the rest of the frame (the latest publisher wins the name, as the
        // per-frame registry did).
        publishPassOutput(pass);
        // What it fills: a pass that WRITES its target fills every image it has, which is what an object-typed
        // declared input is answered from. Linear and idempotent - several passes may fill one target. The predicate
        // is the pass' own (see RenderPass::writesTarget), so a target a pass merely NAMES is not a target this frame
        // holds: a consumer of it is reported instead of reading whatever the last frame left there.
        if (rptr<RenderTarget> drawn_into = pass->renderTarget(); drawn_into != nullptr && pass->writesTarget()) {
            resources_.recordProduced(drawn_into);
        }
    }

    // The last of the compile's checks, and the only one that reads the FRAME's own facts (a target's size) next
    // to a declaration's: whether the picture each pass draws is projected for the aspect of the rectangle it
    // lands in (see collectPictureMismatches).
    collectPictureMismatches(context);

    // And then the frame itself, as the value a backend consumes (see buildFrameValue): the same descriptions the
    // passes would have announced one by one, assembled here, before anything is dispatched - the whole point of
    // the engine's own value (compileFrame) reaching the boundary.
    buildFrameValue(context);
}

void PassTable::schedulePasses()
{
    // The announced key of every compiled pass, in one contiguous buffer the scheduler reads (reused, like its own
    // tables).
    order_keys_.clear();
    order_keys_.reserve(compiled_passes_.size());
    for (const CompiledPass& compiled : compiled_passes_) {
        order_keys_.push_back(compiled.order);
    }
    scheduler_->reset(std::span<const int>(order_keys_.data(), order_keys_.size()));

    const std::uint32_t count = static_cast<std::uint32_t>(compiled_passes_.size());
    for (std::uint32_t index = 0; index < count; ++index) {
        RenderPass* const pass = compiled_passes_[index].pass;
        if (pass == nullptr || !pass->isEnabled()) {
            scheduler_->exclude(index); // a disabled pass neither runs nor orders anything this frame
        }
    }

    // "A pass writes its target" is the producer half, and it is NOT answered here: the pass announces it (see
    // RenderPass::writesTarget), so the edge, the produced table below and the wiring's filler check cannot disagree
    // about who produces what. The camera-less case is why: a pass that issues no draw still CLEARS the target it
    // states, so the old rule here ("a clear is part of a draw") let a consumer run before the clear - a wrong
    // picture with nothing reported, because the other two answers already counted the target as filled.
    const auto add_edges = [this, count](std::uint32_t consumer, const RenderTarget* target) {
        if (target == nullptr) {
            return;
        }
        for (std::uint32_t producer = 0; producer < count; ++producer) {
            if (producer == consumer) {
                continue; // sampling what this pass itself writes is the feedback pattern, not a cycle
            }
            RenderPass* const writer = compiled_passes_[producer].pass;
            if (writer != nullptr && writer->isEnabled() && writer->renderTarget() == target && writer->writesTarget()) {
                scheduler_->addEdge(producer, consumer);
            }
        }
    };

    for (std::uint32_t consumer = 0; consumer < count; ++consumer) {
        RenderPass* const pass = compiled_passes_[consumer].pass;
        if (pass == nullptr || !pass->isEnabled()) {
            continue;
        }
        // ONE LOOP over the ONE declaration list: a target identity (whole, or one attachment's) adds the
        // producer edge by target; a published name adds it by the writer's output name. Nothing here
        // knows which spelling the author used, and nothing can be stated twice and resolved once.
        for (const ImageInput& input : pass->inputs()) {
            switch (input.kind()) {
            case ImageInput::Kind::Image:
                if (rptr<ImageRef> image = input.image(); image != nullptr) {
                    add_edges(consumer, image->target());
                }
                break;
            case ImageInput::Kind::Target: add_edges(consumer, input.target()); break;
            case ImageInput::Kind::Name:
                for (std::uint32_t producer = 0; producer < count; ++producer) {
                    RenderPass* const writer = compiled_passes_[producer].pass;
                    if (producer != consumer && writer != nullptr && writer->isEnabled() && writer->renderTarget() != nullptr &&
                        writer->outputName() == input.name() && writer->writesTarget())
                    {
                        scheduler_->addEdge(producer, consumer);
                    }
                }
                break;
            case ImageInput::Kind::Texture: // the host owns it: there is no producer to order against
            case ImageInput::Kind::None: break;
            }
        }
        if (rptr<RenderTarget> target = pass->renderTarget(); target != nullptr) {
            const DepthView depth = target->sharedDepth();
            if (depth.isValid()) {
                add_edges(consumer, depth.target());
            }
        }
    }

    const detail::PassSchedule& schedule = scheduler_->schedule();
    run_order_.assign(schedule.order.begin(), schedule.order.end());

    // A cycle is a declaration no order can satisfy: its whole component is skipped (every other pass still runs and
    // the frame still presents) and said once per episode, because the members and their mistake do not change.
    for (const std::vector<std::uint32_t>& component : schedule.cycles) {
        String members;
        for (const std::uint32_t member : component) {
            if (!members.empty()) {
                members += String(u8", ");
            }
            members += reportedPassName(compiled_passes_[member].pass);
        }
        noteCompileProblem(compileProblem(u8"engine.compile.cycle",
                                   vn::graphics::DiagnosticCategory::PassProtocolViolation,
                                   vn::format(u8"passes {} declare a dependency cycle (each reads what another writes), which no "
                                              u8"execution order can satisfy: those passes are skipped this frame, and the rest of "
                                              u8"the frame still runs", members),
                                   String{}));
    }
}

void PassTable::buildFrameValue(CompileContext& context)
{
    // EVERY ENABLED PASS HAS AN ENTRY, whether it issues anything or not: "this pass ran and had nothing to
    // issue" is a fact of the frame (its scope opens and closes, and a backend keys per-pass retained state by
    // it), which is not the same fact as "this pass did not run" - a disabled pass has no entry at all.
    //
    // The entries are REUSED rather than rebuilt (see below): a steady frame hands over the same pass list with the
    // same input lists, so it must not free and re-allocate them 60 times a second.
    std::size_t used = 0;
    // Which entries the expansion has to answer, in run order (the passes whose description issued something). It
    // lives on the FRAME, so the two halves share no mutable state: this half fills it, the engine half walks it.
    context.frame.engine_order.clear();
    // A window pass has no target to read a device-pixel size from. The frame states the surface size (converted
    // with the surface's pixel ratio, taken when the frame started - see EngineFrame::deviceSize) on every pass;
    // RenderPass::describe prefers a sub-viewport or the target's own size, so off-screen passes are unaffected.
    const detail::DeviceSize device_size   = context.frame.deviceSize();
    const int                device_width  = device_size.width;
    const int                device_height = device_size.height;
    // Compiled passes and entries are one per index (see compileFrame): the compiled pass is the frame's answer
    // about a pass, the entry is the declaration itself.
    //
    // PER-FRAME CONTENT WORK BELONGS TO THE OBJECT THAT DOES IT (see FrameUpdate): an overlay that repaints itself,
    // a gizmo that mirrors a camera, runs its own update() - the host/chain calls it before this frame is built
    // (SceneView::update), and what it publishes is the value below describes. The frame itself only describes and
    // expands, which is what `record_micros` measures.

    // THE DESCRIPTIONS, each bound to the publication that stands NOW. Nothing here publishes: publishing is the
    // content writer's verb (`Scene::publish`), and the frame takes the value it finds - so a host controls the picture
    // by publishing, and a publication that lands after this frame was built cannot change what it draws.
    for (const std::uint32_t index : run_order_) {
        CompiledPass&     compiled = compiled_passes_[index];
        RenderPass* const pass     = compiled.pass;
        if (pass == nullptr || !pass->isEnabled()) {
            continue; // the scheduler never puts a pass that does not run into the order
        }
        // THIS IS WHAT A PASS COSTS THE FRAME. Under a value-driven frame the work is here: the publication (for the
        // pass that names the scene first), the inputs told, the pass stating its VIEW, and the frame's expansion
        // collecting it (see FrameExpand) - one measured interval, so the number keeps meaning what it always meant.
        // The number is what the table reports per pass (see PassRow::record_micros), which is the
        // host-visible half of a frame; the GPU half is the backend's (see RenderEngine::frameReport). One clock read
        // per pass, not per draw.
        const auto pass_started = std::chrono::steady_clock::now();
        // The declared inputs were resolved by the compile (see compileFrame's compiled passes), and the pass is told them
        // here: they are what a full-screen pass' effect reads, and they are part of what the pass describes.
        detail::PassNode::resolveInputs(*pass, compiled.inputs);

        // Reuse the entry this index had last frame: the input list keeps its capacity (assign, not a fresh copy) and
        // an already-described pass keeps its description's draw list, which fillPassFacts clears but does not free.
        if (used == context.frame.description.passes.size()) {
            context.frame.description.passes.emplace_back();
        }
        FrameDescription::Pass& frame_pass = context.frame.description.passes[used++];
        frame_pass.pass                    = pass;
        frame_pass.order                   = compiled.order;
        frame_pass.inputs.assign(compiled.inputs.begin(), compiled.inputs.end());
        if (!frame_pass.draw.has_value()) {
            frame_pass.draw.emplace();
        }
        detail::PassNode::setDrawSize(*pass, device_width, device_height);
        if (!pass->describe(compiled.content, *frame_pass.draw)) {
            // "This pass issued nothing" must not leave the previous frame's picture behind: the draw goes away and
            // the entry keeps the fact that the pass ran (see the note at the top).
            frame_pass.draw.reset();
        }
        else {
            // THE BOUNDARY THAT SAYS WHOSE PUBLICATION ANSWERS THE VIEW: the pass stated a view, the content's write is
            // already published (see the publication step above), and this is where the frame value stops naming the
            // content and starts naming its rows (see detail::bindSceneDraws). A pass with no content binds nothing -
            // its draws are already what it described.
            if (compiled.content != nullptr) {
                const SceneSnapshotRef publication = publications_.publicationFor(*compiled.content);
                detail::SnapshotSource* const source = publications_.sourceFor(*compiled.content, publication);
                detail::bindSceneDraws(*frame_pass.draw, source);
                if (source == nullptr) {
                    // "You drew a scene that never published": reported once per episode, and the pass draws nothing -
                    // the honest answer, instead of quietly reading the live tree.
                    noteCompileProblem(compileProblem(u8"engine.compile.unpublished_scene",
                                               vn::graphics::DiagnosticCategory::ContentSkipped,
                                               vn::format(u8"pass '{}' draws a scene that was never published: publish it "
                                                          u8"(Scene::publish), or bind a publication before the frame "
                                                          u8"(RenderEngine::bindSnapshot)", reportedPassName(pass)),
                                               reportedPassName(pass)));
                }
            }
            // THE ANSWER IS NOT TAKEN HERE. The pass stated a view and whose content answers it (and the content's
            // write is already published); asking that source for the list is the ENGINE half's step, which runs
            // over the whole described frame (see expandFrameValue) - that is the seam a thread crosses, and it is
            // why it is a function of its own rather than a line in this loop.
            context.frame.engine_order.push_back(detail::EngineFrame::OrderedPass{ index, static_cast<std::uint32_t>(used - 1U) });
        }
        if (index < context.frame.pass_costs.size()) {
            context.frame.pass_costs[index].micros +=
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - pass_started).count());
        }
    }
    // A frame with fewer running passes than the last one drops the surplus entries (the only frame that frees
    // anything here, and it is a frame whose pass set changed).
    if (context.frame.description.passes.size() > used) {
        context.frame.description.passes.resize(used);
    }
}

void PassTable::collectPictureMismatches(CompileContext& context)
{
    // ONE CAMERA, ONE PICTURE ASPECT (see Camera). A pass' picture is projected with its CAMERA's aspect while the
    // rectangle it lands in is its viewport, or the whole target it draws into (the surface, for the window) - and
    // the two agreeing is what makes an unstretched picture. Where they disagree the content was culled for one
    // aspect and drawn into another: a stretched picture, and nothing downstream can see it, because the backend
    // is handed a rectangle and a camera snapshot that are each perfectly legal.
    //
    // Who this CANNOT be about:
    //   * a full-screen pass, whose full-screen triangle is built in clip space and reads no projection (see
    //     BuiltinShaders::fullscreenVertexProgram): its camera states the view the lighting is computed in, so the
    //     rectangle cannot stretch what it draws;
    //   * a pass that is disabled (it draws nothing), has no camera (it issues no draw - see RenderPass::describe;
    //     the clear such a pass may state is not a picture), or has no content (a scene pass with no scene issues
    //     nothing at all);
    //   * an orthographic camera only in the sense that its ASPECT is its window's (see Camera):
    //     the window is what the picture is projected for, so that is what the rectangle is measured against.
    picture_mismatches_this_frame_.clear();

    for (const Entry& entry : entries_) {
        const RenderPass* const pass = entry.pass.get();
        if (pass == nullptr || !pass->isEnabled() || pass->content() == nullptr || pass->camera() == nullptr) {
            continue;
        }
        if (pass->kind() == DrawKind::Fullscreen) {
            continue;
        }

        // The rectangle: the pass' viewport when it named one, else the whole thing it draws into. A window pass
        // (no render target) draws into the surface this frame presents, which is what its rectangle is sized
        // from; a surface nobody has sized yet describes no picture, so there is nothing to check.
        int width  = context.frame.width;
        int height = context.frame.height;
        if (rptr<const RenderTarget> drawn_into = pass->renderTarget(); drawn_into != nullptr) {
            width  = drawn_into->width();
            height = drawn_into->height();
        }
        if (const std::optional<Viewport> viewport = pass->viewport(); viewport.has_value()) {
            width  = viewport->width;
            height = viewport->height;
        }
        if (width <= 0 || height <= 0) {
            continue;
        }

        const Camera& camera    = *pass->camera();
        const std::optional<Camera::OrthographicWindow> window = camera.orthographicWindow();
        const double  picture   = window.has_value() ? orthographicAspect(*window) : camera.aspect();
        const double  rectangle = static_cast<double>(width) / static_cast<double>(height);
        // A sub-pixel difference is a device-pixel rounding, not a mistake: the rectangle of a pane is the pane's
        // logical size scaled by the pixel ratio, and that conversion truncates (see PixelGeometry.hpp's
        // toDeviceSize). A real mismatch - 16:9 against 1:1, a pane against a shared camera - is a dozen times this.
        if (std::abs(rectangle - picture) <= kAspectTolerance * picture) {
            continue;
        }

        auto known = std::find_if(picture_mismatches_last_frame_.begin(),
                                  picture_mismatches_last_frame_.end(),
                                  [&entry](const PictureMismatchEpisode& episode) { return episode.ticket == entry.ticket; });
        PictureMismatchEpisode episode;
        episode.ticket = entry.ticket;
        if (known != picture_mismatches_last_frame_.end()) {
            episode.reported = known->reported;
        }
        if (episode.reported.shouldReport()) {
            noteCompileProblem(compileProblem(u8"engine.compile.picture_shape_mismatch",
                                       vn::graphics::DiagnosticCategory::PassProtocolViolation,
                                       vn::format(u8"pass '{}' draws into a {}x{} rectangle, but its camera is projected for a "
                                                  u8"picture of {} - the picture is stretched (the content was culled for one shape and "
                                                  u8"lands in another). Give the camera the shape of the rectangle it draws into "
                                                  u8"(Camera::setAspect), or draw it into the rectangle the camera is shaped for",
                                                  reportedPassName(pass), width, height, aspectText(picture)),
                                       reportedPassName(pass)));
        }
        picture_mismatches_this_frame_.push_back(std::move(episode));
    }

    picture_mismatches_last_frame_.clear();
    picture_mismatches_this_frame_.swap(picture_mismatches_last_frame_);
    picture_mismatches_this_frame_.clear();
}

void PassTable::resolveTransientTarget(Entry& entry, CompileContext& context)
{
    // The extent: what the declaration states - DEVICE pixels, like `Target::extent` says - or the frame's area, which
    // is the surface this frame was laid out on converted to the same unit (see EngineFrame::deviceSize: one
    // conversion, truncating like every other logical-to-device size in this module). A surface nobody has sized yet is
    // not a reason to build nothing: a 1x1 target keeps the pass' shape defined until the host reports a size.
    const Target&        declared = entry.pass->declaration().target;
    const TransientShape shape    = declared.shape().value_or(TransientShape{});
    const DeviceSize     frame_extent = context.frame.deviceSize();
    int                  width        = declared.extent().has_value() ? declared.extent()->width : frame_extent.width;
    int                  height       = declared.extent().has_value() ? declared.extent()->height : frame_extent.height;
    if (width <= 0 || height <= 0) {
        width  = 1;
        height = 1;
    }

    FrameResources::TransientResolution resolution = resources_.resolveTransient(declared.name(), shape, width, height);
    if (resolution.retired != nullptr) {
        context.retired_transients.push_back(std::move(resolution.retired));
    }
    entry.transient = std::move(resolution.target);
    if (resolution.fresh) {
        // A NEW OBJECT AT THIS ADDRESS: whatever episode the old target left behind describes a different target.
        // The refused view kept its own image alive; only the row's key has to go before the new target is checked.
        clearDepthViewConflictsFor(entry.transient.get());
    }
    // THE PASS' DEPTH EDGE APPLIES TO THE TARGET IT ACTUALLY DRAWS INTO (`PassDesc::depth_view`): an explicit target
    // received it when the node adopted the declaration (RenderPass::adoptDesc), but a transient target exists only
    // here, and a pass-table change replaces it - so the edge is applied to the resolved instance on every compile, and a
    // second, different declaration for the same transient target is refused once per pair exactly like an explicit
    // target's (the first declaration stands).
    if (entry.transient != nullptr && entry.pass->declaration().depth_view.has_value()) {
        const DepthView declared_view = *entry.pass->declaration().depth_view;
        if (declared_view.isValid()) {
            const DepthView current = entry.transient->sharedDepth();
            if (current.isValid() && current.target() != declared_view.target()) {
                if (firstDepthViewConflict(entry.transient.get(), declared_view)) {
                    // A compile problem, not an immediate report: the caller emits it after releasing the table lock,
                    // and its subject travels with it so a host can badge the pass it is about.
                    const String subject = reportedPassName(entry.pass.get());
                    noteCompileProblem(compileProblem(
                        u8"engine.compile.depth_view_conflict", vn::graphics::DiagnosticCategory::UnsupportedRequest,
                        vn::format(u8"pass '{}' names a different depth view for one target than the edge it already carries; "
                                   u8"the first declaration stands and this one is refused", subject),
                        subject));
                }
                PassDesc adopted = entry.pass->declaration();
                adopted.depth_view.reset();
                detail::PassNode::adopt(*entry.pass, std::move(adopted));
            }
            else {
                entry.transient->shareDepth(declared_view);
            }
        }
        else {
            // An engaged invalid view is the explicit "draw against no borrowed depth" statement.
            entry.transient->shareDepth(declared_view);
        }
    }
    // THE RESOLUTION IS EXECUTION STATE, not a rewrite of the declaration: the pass keeps saying "I asked for this
    // identity" while the frame that resolved it answers `renderTarget()` (see detail::PassNode::resolveTarget).
    detail::PassNode::resolveTarget(*entry.pass, entry.transient);
}

void PassTable::resolvePassInputs(rptr<RenderPass> pass, std::vector<ImageSource>& out)
{
    out.clear();
    if (pass == nullptr) {
        return;
    }

    // ONE DECLARATION LIST, ONE ENTRY PER ANSWER (see PassDesc::inputs): the kind says which identity the
    // author stated, so resolution is a switch rather than a precedence rule - a wire stated once is
    // resolved once. An input that did not resolve keeps its position (an empty ImageSource), because the
    // positions ARE the binding order the backend draws with.
    const std::vector<ImageInput>& declared = pass->inputs();
    if (declared.empty()) {
        return;
    }
    out.reserve(declared.size());
    for (const ImageInput& input : declared) {
        switch (input.kind()) {
        case ImageInput::Kind::Image:
            if (rptr<ImageRef> image = input.image(); image != nullptr) {
                rptr<RenderTarget> target = resolveDeclaredImage(pass, *image);
                out.push_back(target != nullptr ? ImageSource::producedImage(target, image->attachment(), image->kind() == ImageRef::Kind::Depth)
                                                : ImageSource{});
            }
            else {
                out.push_back(ImageSource{});
            }
            break;
        case ImageInput::Kind::Target:
        {
            rptr<RenderTarget> target   = input.target();
            rptr<RenderTarget> resolved = target != nullptr ? resolveDeclaredTarget(pass, target) : nullptr;
            out.push_back(resolved != nullptr ? ImageSource::producedTarget(resolved) : ImageSource{});
            break;
        }
        case ImageInput::Kind::Name:
        {
            // THE FRAME'S OWN RESOLUTION (C23): the bindings this frame's head took, not the live table - a host
            // publish landing mid-compile answers on the next frame, so the compiled pass, the seeding and the wiring checks of
            // one frame answer one set of bindings.
            rptr<RenderTarget> resolved = resources_.resolveForFrame(input.name());
            out.push_back(resolved != nullptr ? ImageSource::producedTarget(resolved) : ImageSource{});
            break;
        }
        case ImageInput::Kind::Texture:
            if (const sptr<Texture> texture = input.texture(); texture != nullptr) {
                out.push_back(ImageSource::imported(texture, input.sampler()));
            }
            else {
                out.push_back(ImageSource{});
            }
            break;
        case ImageInput::Kind::None: out.push_back(ImageSource{}); break;
        }
    }

    // A NAME IS AN ALTERNATIVE, not a promise: a pass may declare a fallback list of names, so a name that
    // resolved to nothing while another entry did resolve is not a mistake and stays quiet. Only when
    // NOTHING in the list resolved does the frame say so - for the first name the pass declared, once per
    // episode (a mixed list that failed whole already had its object identities reported by
    // collectUnproducedInputs, so this sentence names the other half of the wiring).
    const bool any_resolved = std::any_of(out.begin(), out.end(), [](const ImageSource& source) { return static_cast<bool>(source); });
    if (any_resolved) {
        return;
    }
    for (const ImageInput& input : declared) {
        if (input.kind() != ImageInput::Kind::Name) {
            continue;
        }
        noteCompileProblem(compileProblem(u8"engine.compile.input_not_produced",
                                   vn::graphics::DiagnosticCategory::ContentSkipped,
                                   vn::format(u8"pass '{}' declared input '{}' but no pass published it this frame; the pass "
                                              u8"draws nothing (check the producer's order, its enabled state and its output "
                                              u8"name)", reportedPassName(pass), input.name()),
                                   reportedPassName(pass)));
        break;
    }
}

void PassTable::publishPassOutput(rptr<RenderPass> pass)
{
    if (pass == nullptr) {
        return;
    }
    const String& name = pass->outputName();
    if (name.empty()) {
        return; // an empty name is how a pass says "do not publish me": not a problem to report
    }
    rptr<RenderTarget> target = pass->renderTarget();
    if (target == nullptr) {
        // The registry hands out a SAMPLEABLE target, and a pass rendering into the window has none. Reported
        // instead of dropping the declaration: a consumer of that name would otherwise be told "nothing
        // produced it this frame", pointing at the consumer for the producer's mistake.
        noteCompileProblem(compileProblem(u8"engine.compile.output_to_window",
                                   vn::graphics::DiagnosticCategory::ContentSkipped,
                                   vn::format(u8"pass '{}' publishes the output name '{}' but renders into the window (no render "
                                              u8"target), so nothing is published and a consumer of '{}' finds nothing — give the "
                                              u8"pass a render target, or drop the output name",
                                              reportedPassName(pass), name, name),
                                   reportedPassName(pass)));
        return;
    }
    // RECORDING ANSWERS WHAT THE NAME SERVED BEFORE (see FrameResources::recordPublication): two passes publishing
    // DIFFERENT targets under one name means every consumer of that name silently gets whichever pass ran last, and
    // only the whole table can see the collision (each pass is individually valid).
    if (rptr<RenderTarget> previous = resources_.recordPublication(pass, target); previous != nullptr && previous != target) {
        const String first  = previous->name().empty() ? String(u8"(unnamed)") : previous->name();
        const String second = target->name().empty() ? String(u8"(unnamed)") : target->name();
        noteCompileProblem(compileProblem(u8"engine.compile.duplicate_output",
                                   vn::graphics::DiagnosticCategory::ContentSkipped,
                                   vn::format(u8"pass output '{}' is published by two passes this frame (targets '{}' and "
                                              u8"'{}'); every consumer of '{}' samples whichever pass ran last",
                                              name, first, second, name),
                                   String{}));
    }
}

void PassTable::noteCompileProblem(const vn::graphics::RenderDiagnostic& diagnostic)
{
    // One problem per sentence per frame: the checks visit a subject once, but a subject can be reached from
    // more than one direction (a second and a third claimant of one image), and one mistake should read as one
    // message. The episode rule decides whether it is said out loud at all (see reportCompileProblems).
    const auto known = std::find_if(compile_problems_.begin(), compile_problems_.end(), [&diagnostic](const vn::graphics::RenderDiagnostic& problem) {
        return problem.message == diagnostic.message;
    });
    if (known == compile_problems_.end()) {
        compile_problems_.push_back(diagnostic);
    }
}

bool PassTable::unusableInputReported(rptr<const RenderPass> pass, const OutputIdentity& identity) const noexcept
{
    const auto key = std::make_pair(pass, identity);
    return std::any_of(unusable_inputs_this_frame_.begin(),
                       unusable_inputs_this_frame_.end(),
                       [&key](const std::pair<rptr<const RenderPass>, OutputIdentity>& entry) {
                           return entry.first == key.first && entry.second.target == key.second.target && entry.second.attachment == key.second.attachment &&
                                  entry.second.depth == key.second.depth && entry.second.declared == key.second.declared;
                       });
}

void PassTable::reportCompileProblems()
{
    for (const vn::graphics::RenderDiagnostic& problem : compile_problems_) {
        const auto previous = std::find_if(last_compile_problems_.begin(), last_compile_problems_.end(), [&problem](const vn::graphics::RenderDiagnostic& earlier) {
            return problem.message == earlier.message;
        });
        if (previous != last_compile_problems_.end()) {
            continue; // the same problem, in the same words: this episode has already been said
        }
        // THE WHOLE DIAGNOSTIC IS RE-EMITTED: the code, the category and the subject the check stated survive the
        // episode rule - flattening them here is what used to turn every compiled problem into "content skipped".
        diagnostics_.report(problem);
    }
    // What this compile found becomes what the next compile compares against: a problem that is gone drops out,
    // so the same breakage later is a new episode.
    last_compile_problems_.swap(compile_problems_);
    compile_problems_.clear();
}

rptr<RenderTarget> PassTable::resolveDeclaredTarget(rptr<RenderPass> pass, rptr<RenderTarget> target)
{
    // Resolved against what the frame has produced so far (FrameResources): a target the frame fills LATER is
    // not something this pass can read, which is the same answer the per-pass resolution used to give.
    if (resources_.wasProduced(static_cast<rptr<const RenderTarget>>(target))) {
        return target;
    }
    // A pass reading what it draws into is the feedback pattern, and whether the actual draw call is
    // a feedback loop is the BACKEND's to judge (the shipped backend rejects source == destination and
    // says so): this layer stays quiet about it, so one mistake is reported once.
    if (pass->renderTarget() == target) {
        return nullptr;
    }
    reportUnproducedInput(pass, OutputIdentity::targetOf(*target),
                          vn::format(u8"the input target '{}'", target->name().empty() ? String(u8"(unnamed target)") : target->name()));
    return nullptr;
}

rptr<RenderTarget> PassTable::resolveDeclaredImage(rptr<RenderPass> pass, const ImageRef& image)
{
    rptr<RenderTarget> target = image.target();
    if (target == nullptr) {
        // An unbound declaration names nothing that can be read this frame. The wiring check already
        // reports the declaration itself; nothing more to say per frame.
        return nullptr;
    }
    const bool depth_usable = (image.kind() != ImageRef::Kind::Depth) || target->hasDepth();
    const bool produced     = resources_.wasProduced(static_cast<rptr<const RenderTarget>>(target));
    if (depth_usable && produced) {
        return target;
    }
    // Same as above: a pass that reads the target it draws into is the feedback pattern, judged by
    // the backend (the depth case included — its layout is the backend's business).
    if (pass->renderTarget() == target) {
        return nullptr;
    }
    reportUnproducedInput(pass, OutputIdentity::of(image), vn::format(u8"the input image '{}'", image.label()));
    return nullptr;
}

void PassTable::reportUnproducedInput(rptr<RenderPass> pass, const OutputIdentity& identity, const String& what)
{
    // A wire the structural check already reported THIS compile (no producer at all, or one registered too
    // late) is ONE problem: the resolution does not repeat it in frame terms. Both are collected by the same
    // compile (see collectWiringProblems), so this is a question about this frame, not about the last episode.
    if (unusableInputReported(pass, identity)) {
        return;
    }
    noteCompileProblem(compileProblem(u8"engine.pass.input_not_produced",
                               vn::graphics::DiagnosticCategory::ContentSkipped,
                               vn::format(u8"pass '{}' declares {} but nothing produced it this frame, so the pass draws "
                                          u8"nothing (check the producer's order and its enabled state)",
                                          reportedPassName(pass), what),
                               reportedPassName(pass)));
}

OutputIdentity OutputIdentity::of(const ImageRef& image) noexcept
{
    OutputIdentity identity;
    identity.target     = image.target();
    identity.attachment = image.attachment();
    identity.depth      = (image.kind() == ImageRef::Kind::Depth);
    // Only while there is no address: the object is all the identity that exists yet.
    identity.declared   = (identity.target == nullptr) ? &image : nullptr;
    return identity;
}

OutputIdentity OutputIdentity::colorOf(const RenderTarget& target, int attachment) noexcept
{
    OutputIdentity identity;
    identity.target     = &target;
    identity.attachment = attachment;
    return identity;
}

OutputIdentity OutputIdentity::depthOf(const RenderTarget& target) noexcept
{
    OutputIdentity identity;
    identity.target     = &target;
    identity.attachment = 0; // a depth attachment has no colour index; `depth` is what tells them apart
    identity.depth      = true;
    return identity;
}

OutputIdentity OutputIdentity::targetOf(const RenderTarget& target) noexcept
{
    OutputIdentity identity;
    identity.target     = &target;
    identity.attachment = kWholeTarget;
    return identity;
}

bool OutputIdentity::operator<(const OutputIdentity& other) const noexcept
{
    if (target != other.target) {
        // std::less, not the built-in `<`: comparing unrelated pointers with `<` is unspecified,
        // and these keys are addresses of distinct objects (as CollisionPair does for pairs).
        return std::less<const void*>{}(target, other.target);
    }
    if (target == nullptr) {
        // Both unbound: the declared object is the only identity there is.
        return std::less<const void*>{}(declared, other.declared);
    }
    if (depth != other.depth) {
        return depth < other.depth;
    }
    return attachment < other.attachment;
}

void WiringReport::clear() noexcept
{
    filled.clear();
    claimed.clear();
    colliding.clear();
    unbound.clear();
    promised_images.clear();
}

const Declaration* WiringReport::findFilled(rptr<const RenderTarget> target) const noexcept
{
    const auto it = std::find_if(filled.begin(), filled.end(), [target](const Declaration& entry) { return entry.target == target; });
    return it == filled.end() ? nullptr : &*it;
}

void WiringReport::noteFilled(Declaration declaration)
{
    if (findFilled(declaration.target) == nullptr) {
        filled.push_back(std::move(declaration));
    }
}

const Declaration* WiringReport::findClaimed(const OutputIdentity& identity) const noexcept
{
    const auto it = std::find_if(claimed.begin(), claimed.end(), [&identity](const Declaration& entry) { return entry.identity == identity; });
    return it == claimed.end() ? nullptr : &*it;
}

void WiringReport::noteColliding(const OutputIdentity& identity)
{
    const auto known = std::any_of(colliding.begin(), colliding.end(), [&identity](const OutputIdentity& entry) { return entry == identity; });
    if (!known) {
        colliding.push_back(identity);
    }
}

bool WiringReport::isColliding(const OutputIdentity& identity) const noexcept
{
    return std::any_of(colliding.begin(), colliding.end(), [&identity](const OutputIdentity& entry) { return entry == identity; });
}

void WiringReport::noteUnbound(rptr<const ImageRef> image, rptr<const RenderPass> pass, bool as_output)
{
    const auto known = std::any_of(unbound.begin(), unbound.end(), [image](const UnboundDeclaration& entry) { return entry.image == image; });
    if (!known) {
        unbound.push_back(UnboundDeclaration{ image, pass, as_output });
    }
}

String targetName(rptr<const RenderTarget> target)
{
    if (target == nullptr) {
        return String(u8"(no target)");
    }
    return target->name().empty() ? String(u8"(unnamed target)") : target->name();
}

String drawnIntoName(rptr<const RenderPass> pass)
{
    rptr<const RenderTarget> drawn_into = pass->renderTarget();
    return (drawn_into == nullptr) ? String(u8"the window") : targetName(drawn_into);
}

String identityName(const OutputIdentity& identity)
{
    if (identity.attachment == OutputIdentity::kWholeTarget) {
        return vn::format(u8"the images of target '{}'", targetName(identity.target));
    }
    if (identity.depth) {
        return vn::format(u8"the depth of target '{}'", targetName(identity.target));
    }
    return vn::format(u8"an image of target '{}'", targetName(identity.target));
}

void PassTable::collectWiringProblems()
{
    // Every pass on its own is valid, so only the whole table can see these; and they are properties of the
    // DECLARATION, not of a frame's outcome. Run as part of the compile, so the answer is about THIS frame;
    // what is REPORTED is decided once, by comparing this list with the previous compile's (see
    // reportCompileProblems) - the checks below only say what they found.
    //
    // FOUR PHASES, IN AN ORDER THAT IS A DEPENDENCY: a consumer may be registered before its producer, so the
    // producers are collected before any consumer is judged (phase 1 -> 2); a fullscreen pass is judged on its own
    // declaration alone (phase 3); and an unbound image is spoken about only once the collision check has had its
    // chance to speak for the same object (phase 1 -> 4).
    wiring_.clear();
    collectOutputClaims();
    collectUnproducedInputs();
    collectFullscreenPassProblems();
    collectUnboundImages();
}

void PassTable::collectOutputClaims()
{
    // PHASE 1: WHO FILLS AND WHO CLAIMS. A pass that WRITES its target fills every attachment it has (see
    // RenderPass::writesTarget - the declaration's own answer, where a clear counts as much as a draw), and a promise
    // claims the image (or images) it names. The fillers come from ALL passes (a declaration is a declaration), the claims
    // from the ENABLED ones only — what the collision report is about is "whoever runs last silently wins", and a
    // disabled pass runs nothing.
    //
    // A host binding (publish) is filled by the HOST: it is there from the start of the frame and no pass owns its
    // hand-off, so a declared input addressing it is answered like one addressing a pass' target.
    for (const auto& binding : resources_.frameBindings()) {
        if (binding.second != nullptr) {
            wiring_.noteFilled(Declaration{ nullptr, binding.second.get(), nullptr, 0 });
        }
    }

    for (std::size_t index = 0; index < entries_.size(); ++index) {
        RenderPass* pass = entries_[index].pass.get();
        if (pass == nullptr) {
            continue;
        }

        // THE DECLARATION'S OWN SHAPE (see Target): `Target` is closed, so the only missing fact it can still state
        // is a payload - an explicit form with a null target, or a transient with an empty identity; reported here
        // instead of letting a pass draw into a target nobody named.
        if (!pass->declaration().target.isValid()) {
            noteCompileProblem(compileProblem(u8"engine.pass.target_invalid",
                                       vn::graphics::DiagnosticCategory::ContentSkipped,
                                       vn::format(u8"pass '{}' states a Target with no usable payload: an explicit target "
                                                  u8"with no RenderTarget, or a transient target with no identity",
                                                  reportedPassName(pass)),
                                       reportedPassName(pass)));
        }

        // A pass that WRITES its target fills it: every attachment it has holds this pass' content afterwards
        // (a clear is one of the ways it writes - see RenderPass::writesTarget, the ONE predicate this check, the
        // scheduler and the produced table share). This is the physical fact the input rules below are answered
        // from, so a pass that announces nothing does not make its declared target a filled one.
        if (rptr<RenderTarget> drawn_into = pass->renderTarget(); drawn_into != nullptr && pass->writesTarget()) {
            wiring_.noteFilled(Declaration{ nullptr, drawn_into, pass, index });
        }

        // A content pass whose mask selects nothing. Legal (see PassDesc::layer_mask), and nearly always a
        // mistake, so it is said once per episode instead of showing up later as an empty picture with no
        // reason attached. The sentence states the declaration, not an outcome: what a pass does with a
        // content scene is the pass' own business (a full-screen pass uses one for its lights, not for a walk).
        if (pass->layerMask() == 0 && pass->content() != nullptr) {
            noteCompileProblem(compileProblem(u8"engine.pass.layer_mask_empty",
                                       vn::graphics::DiagnosticCategory::ContentSkipped,
                                       vn::format(u8"pass '{}' has a layer mask of 0, so no layer of its content is "
                                                  u8"selected — state the layers it draws (PassDesc::layer_mask / "
                                                  u8"Node::setLayers)", reportedPassName(pass)),
                                       reportedPassName(pass)));
        }

        if (!pass->isEnabled()) {
            continue;
        }

        // A promise that names a WHOLE target: it claims every image of the target the pass DRAWS INTO (see
        // Output::Kind). A window pass has no target, so its promise is about nothing and is reported.
        if (pass->declaration().output.kind() == Output::Kind::WholeTarget && pass->renderTarget() == nullptr) {
            noteCompileProblem(compileProblem(u8"engine.pass.output_target_mismatch",
                                       vn::graphics::DiagnosticCategory::ContentSkipped,
                                       vn::format(u8"pass '{}' promises the whole of its target as its output but draws into "
                                                  u8"the window, so the promise is about content this pass never writes",
                                                  reportedPassName(pass)),
                                       reportedPassName(pass)));
        }
        if (rptr<RenderTarget> promised = pass->outputTarget(); promised != nullptr) {
            wiring_.noteFilled(Declaration{ nullptr, promised, pass, index });

            std::vector<OutputIdentity>& promised_images = wiring_.promised_images;
            promised_images.clear();
            promised_images.reserve(static_cast<std::size_t>(promised->colorCount()) + 1);
            for (int attachment = 0; attachment < promised->colorCount(); ++attachment) {
                promised_images.push_back(OutputIdentity::colorOf(*promised, attachment));
            }
            if (promised->hasDepth()) {
                // The depth of a promised target is part of the promise, and it is a DIFFERENT
                // image from colour attachment 0 (which is why the identity carries the kind).
                promised_images.push_back(OutputIdentity::depthOf(*promised));
            }

            for (const auto& identity : promised_images) {
                const Declaration* entry = wiring_.findClaimed(identity);
                if (entry == nullptr) {
                    wiring_.claimed.push_back(Declaration{ nullptr, promised, pass, index, identity });
                    continue;
                }
                if (entry->pass == pass) {
                    continue; // one pass claiming twice is one claim
                }
                wiring_.noteColliding(identity);
                {
                    noteCompileProblem(compileProblem(u8"engine.pass.output_collision",
                                               vn::graphics::DiagnosticCategory::ContentSkipped,
                                               vn::format(u8"two passes ('{}' and '{}') claim {} as their output, so a "
                                                          u8"consumer of it gets whichever pass runs last",
                                                          reportedPassName(entry->pass), reportedPassName(pass), identityName(identity)),
                                               String{}));
                }
            }
        }

        // A fine promise that names ONE image: the address is the claim, so two passes that each
        // declared their OWN ImageRef for one image are caught as well — the host may build its
        // wiring out of two references to the same attachment and never notice.
        if (rptr<ImageRef> output = pass->output(); output != nullptr) {
            // An UNBOUND promise cannot be checked at all: there is no target to compare with the
            // one this pass renders into, so a promise about nothing would pass unnoticed — and no
            // consumer could resolve it either (an unbound identity has no address). Reported once
            // per image, here (the producer side) so the consumer side below stays quiet about the
            // same object.
            if (!output->isBound()) {
                // Recorded, not reported yet: if another pass also claims this image, the collision
                // report below names both passes and the image, and binding the image alone would not
                // fix a double claim — one mistake, one message. Phase 4 reports the rest.
                wiring_.noteUnbound(output, pass, true);
            }
            // Same rule as the coarse form: a fine promise is about a target this pass has to write.
            rptr<RenderTarget> promised_target = output->target();
            if (promised_target != nullptr && pass->renderTarget() != promised_target) {
                noteCompileProblem(compileProblem(u8"engine.pass.output_image_mismatch",
                                           vn::graphics::DiagnosticCategory::ContentSkipped,
                                           vn::format(u8"pass '{}' promises the image '{}' of target '{}' as its output but "
                                                      u8"renders into '{}', so the promise is about content this pass never "
                                                      u8"writes", reportedPassName(pass), output->label(), targetName(promised_target),
                                                      drawnIntoName(pass)),
                                           reportedPassName(pass)));
            }
            const OutputIdentity identity = OutputIdentity::of(*output);
            const Declaration*   entry    = wiring_.findClaimed(identity);
            if (entry == nullptr) {
                wiring_.claimed.push_back(Declaration{ output, output->target(), pass, index, identity });
            }
            else if (entry->pass != pass) {
                wiring_.noteColliding(identity);
                {
                    const String first  = reportedPassName(entry->pass);
                    const String second = reportedPassName(pass);
                    // One format string per branch: the cases do not print the same thing (one image
                    // declared twice, two images that turn out to be one attachment, or an image
                    // claimed next to a whole target).
                    const String message =
                        (entry->image == output)
                            ? vn::format(u8"image '{}' is declared as the output of two passes ('{}' and '{}'); a consumer of "
                                         u8"it gets whichever pass runs last", output->label(), first, second)
                        : (entry->image != nullptr)
                            ? vn::format(u8"two passes ('{}' and '{}') declared DIFFERENT images ('{}' and '{}') that are the "
                                         u8"same attachment of one target; a consumer of it gets whichever pass runs last",
                                         first, second, entry->image->label(), output->label())
                            : vn::format(u8"two passes ('{}' and '{}') claim the image '{}' of target '{}', one of them as part "
                                         u8"of the whole target; a consumer of it gets whichever pass runs last", first, second,
                                         output->label(), targetName(output->target()));
                    noteCompileProblem(detail::engineProblem(u8"engine.pass.output_collision",
                                                             vn::graphics::DiagnosticCategory::ContentSkipped,
                                                             message,
                                                             String{}));
                }
            }
        }
    }
}

void PassTable::collectUnproducedInputs()
{
    // PHASE 2: EVERY DECLARED INPUT ITS CONSUMER CANNOT DRAW FROM - nobody fills the image (or the whole target), or
    // the image asked for is a depth the target does not have. WHERE the producer was registered is not a wiring
    // fact: the scheduler orders a later-announced producer first (see schedulePasses), so registration order says
    // nothing about execution order.
    for (const Entry& entry : entries_) {
        RenderPass* pass = entry.pass.get();
        if (pass == nullptr) {
            continue;
        }

        // ONE LOOP over the ONE declaration list (see PassDesc::inputs): a whole-target identity and a
        // one-image identity have different wiring rules (a target is filled by whatever draws into it, an
        // image by whatever promises that same image), so the KIND picks the rule - not a second list.
        for (const ImageInput& input : pass->inputs()) {
            if (input.kind() == ImageInput::Kind::Target) {
                rptr<RenderTarget> target = input.target();
                if (target == nullptr) {
                    continue;
                }
                const OutputIdentity identity = OutputIdentity::targetOf(*target);
                const Declaration*   entry    = wiring_.findFilled(target);
                if (entry != nullptr) {
                    // Its own pass or another one: either way something fills it - and a pass reading what it
                    // draws into is the feedback loop the backend supports on purpose (an overlay reading the
                    // frame it is about to composite into). The scheduler orders the other pass before this one.
                    continue;
                }
                // The structural check speaks for this wire; the collect keeps its subject so the RESOLUTION of the
                // same input stays quiet about it (see unusableInputReported / reportUnproducedInput).
                unusable_inputs_this_frame_.emplace(pass, identity);
                {
                    const String consumer = reportedPassName(pass);
                    const String message  = vn::format(u8"pass '{}' declares the input target '{}' but no pass writes it, so "
                                                       u8"nothing fills it", consumer, targetName(target));
                    noteCompileProblem(detail::engineProblem(u8"engine.pass.input_target_not_produced",
                                                             vn::graphics::DiagnosticCategory::ContentSkipped,
                                                             message,
                                                             consumer));
                }
                continue;
            }
            if (input.kind() != ImageInput::Kind::Image) {
                continue; // a name is resolved against the published outputs; an imported texture needs no producer
            }
            rptr<ImageRef> image = input.image();
            if (image == nullptr) {
                continue;
            }
            const OutputIdentity identity = OutputIdentity::of(*image);
            // An UNBOUND image can never be delivered (resolveDeclaredImage returns null for it, and
            // deliberately says nothing — declaring it is what is wrong). Reported once per IMAGE:
            // by the producer side above when a pass declares it as its output, otherwise here.
            if (!image->isBound()) {
                wiring_.noteUnbound(image, pass, false);
                continue;
            }
            // An unbound image has no address, so no target account can say anything about it: only
            // a promise of that same object can.
            const Declaration* claim = wiring_.findClaimed(identity);
            const Declaration* entry = (identity.target != nullptr) ? wiring_.findFilled(identity.target) : nullptr;

            // A pass that promises the very image it reads, or draws into its target, is a feedback
            // loop the backend supports on purpose (an overlay reading the frame it composites
            // into): never a bogus wire.
            if ((claim != nullptr && claim->pass == pass) || (entry != nullptr && entry->pass == pass)) {
                continue;
            }

            // Whoever can fill the image: a pass that promises this very image, a pass that draws into its target
            // (drawing into a target fills all of its images), or the host (a host binding is filled by the host).
            // WHERE that pass sits in registration order is not a question any more: the scheduler orders it.
            const bool has_filler = claim != nullptr || entry != nullptr;

            if (has_filler && (!identity.depth || identity.target->hasDepth())) {
                continue; // filled, by a pass the scheduler orders before this one (or by the host)
            }

            // The structural check speaks for this wire; the collect keeps its subject so the RESOLUTION of the
            // same input stays quiet about it (see unusableInputReported / reportUnproducedInput).
            unusable_inputs_this_frame_.emplace(pass, identity);
            {
                const String consumer = reportedPassName(pass);
                // Two problems, two fixes: nobody declares it, or the target simply has no depth.
                const String message  = !has_filler
                                            ? vn::format(u8"pass '{}' declares the input image '{}' but no pass declares it as "
                                                         u8"an output, so nothing fills it", consumer, image->label())
                                            : vn::format(u8"pass '{}' declares the input image '{}' (the depth of target '{}') "
                                                         u8"but that target has no depth attachment, so nothing fills it",
                                                         consumer, image->label(), targetName(identity.target));
                noteCompileProblem(detail::engineProblem(u8"engine.pass.input_image_not_produced",
                                                         vn::graphics::DiagnosticCategory::ContentSkipped,
                                                         message,
                                                         consumer));
            }
        }
    }
}

void PassTable::collectFullscreenPassProblems()
{
    // PHASE 3: A FULL-SCREEN PASS THAT CANNOT DRAW WHAT IT DECLARES. Every one of these is a property of the
    // DECLARATION (nothing else can see them: the backend only ever sees "a pass with nothing to draw"), they are
    // found by the compile (so the frame they belong to is the frame that says so), and they are checked in the
    // order a host has to fix them — each check `continue`s, because the next one is moot until this one is
    // answered and one mistake should read as one message.
    for (const auto& entry : entries_) {
        const RenderPass* pass = entry.pass.get();
        if (pass == nullptr || !pass->isEnabled() || pass->kind() != DrawKind::Fullscreen) {
            continue;
        }

        // 1. No program: the shading is a CHOICE the host makes (a full-screen pass has no implicit one —
        // there is no "plain copy" a backend fills in), so a pass without a program draws nothing.
        // This is the first thing to answer, and it is the one a host is most likely to hit: the
        // picture a pass draws is exactly what it named.
        if (pass->program() == nullptr) {
            {
                noteCompileProblem(detail::engineProblem(u8"engine.screen.no_program",
                                                  vn::graphics::DiagnosticCategory::ContentSkipped,
                                                  vn::format(u8"pass '{}' is a full-screen pass with no program, so it can never "
                                                             u8"draw: name one (BuiltinShaders::fullscreenCopyProgram() for a "
                                                             u8"plain copy of the source's colour attachment, "
                                                             u8"deferredLightProgram() for deferred lighting, or your own "
                                                             u8"fragment stage)", reportedPassName(pass)),
                                                  reportedPassName(pass)));
            }
            continue;
        }

        // 2. No input at all: it samples one input and returns without it. Not "an input that failed to
        // resolve", nor "an input nobody fills" (phase 2).
        if (pass->inputs().empty()) {
            {
                noteCompileProblem(detail::engineProblem(u8"engine.screen.no_input",
                                                  vn::graphics::DiagnosticCategory::ContentSkipped,
                                                  vn::format(u8"pass '{}' is a full-screen pass that declares no input, so it can "
                                                             u8"never draw (state one in PassDesc::inputs - ImageInput::byTarget "
                                                             u8"for a whole published target, byName for a published name, "
                                                             u8"byTexture for an imported texture)", reportedPassName(pass)),
                                                  reportedPassName(pass)));
            }
            continue;
        }

        // 3. No camera: the fullscreen path builds the pass' view from it and pushes the scene's
        // lights through that view space, so without one the pass describes nothing and the frame hands the
        // backend no draw at all. The fix is static (PassDesc::camera), and a host would otherwise see a
        // post-process that never appears with no reason for it.
        if (pass->camera() == nullptr) {
            {
                noteCompileProblem(detail::engineProblem(u8"engine.screen.no_camera",
                                                  vn::graphics::DiagnosticCategory::ContentSkipped,
                                                  vn::format(u8"pass '{}' has a fullscreen program but no camera, so it can never "
                                                             u8"draw: the fullscreen path builds its view from the pass camera (and "
                                                             u8"pushes the scene's lights through it) — state the pass' camera "
                                                             u8"(PassDesc::camera)", reportedPassName(pass)),
                                                  reportedPassName(pass)));
            }
        }
    }
}

void PassTable::collectUnboundImages()
{
    // PHASE 4: A DECLARED IMAGE NOBODY BOUND TO A TARGET. An unbound identity has no address, so nothing can be
    // delivered through it (resolveDeclaredImage() returns null and says nothing, because declaring it is what is
    // wrong) and the promise check had nothing to compare with the target the pass renders into. One report per
    // IMAGE: a producer and its consumers share the same unbound object. An image whose double claim the collision
    // check already reported is skipped — that message names both passes and the fix, and one mistake gets one
    // message.
    for (const UnboundDeclaration& unbound : wiring_.unbound) {
        if (wiring_.isColliding(OutputIdentity::of(*unbound.image))) {
            continue;
        }
        noteCompileProblem(detail::engineProblem(
            u8"engine.pass.image_unbound",
            vn::graphics::DiagnosticCategory::ContentSkipped,
            unbound.as_output
                ? vn::format(u8"pass '{}' declares the output image '{}' but that image is not bound to a target, so no "
                             u8"consumer can resolve it and the promise cannot be checked against what the pass renders "
                             u8"into — bind it (ImageRef::bind(target, attachment))",
                             reportedPassName(unbound.pass), unbound.image->label())
                : vn::format(u8"pass '{}' declares the input image '{}' but that image is not bound to a target, so nothing "
                             u8"can fill it — bind it (ImageRef::bind(target, attachment))",
                             reportedPassName(unbound.pass), unbound.image->label()),
            reportedPassName(unbound.pass)));
    }
}

} // namespace detail

VN_GRAPHICS_NS_END

#include <vine/graphics/Plan.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "PassScheduler.hpp"
#include "TransientIdentity.hpp"

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief Converts an SDK-built ASCII number to the string type a report is assembled from.
 *
 * @param text ASCII text (the SDK's reports carry every number as digits).
 * @return The same text as a u8 string.
 */
String toU8(const std::string& text)
{
    return String(std::u8string(text.begin(), text.end()));
}

/** @brief Spells a count for a report (see toU8). */
String digits(std::size_t value)
{
    return toU8(std::to_string(value));
}

/**
 * @brief Spells one colour format for a report (the vocabulary a declaration uses, not a device format).
 *
 * @param format The format to spell.
 * @return Its enumerator name as ASCII, or "?" for a value outside the set.
 */
const char* colourFormatText(const RenderTarget::ColorFormat format) noexcept
{
    switch (format) {
    case RenderTarget::ColorFormat::RGBA8: return "RGBA8";
    case RenderTarget::ColorFormat::RGBA16F: return "RGBA16F";
    case RenderTarget::ColorFormat::RGBA32F: return "RGBA32F";
    case RenderTarget::ColorFormat::R8: return "R8";
    case RenderTarget::ColorFormat::RG8: return "RG8";
    case RenderTarget::ColorFormat::R16F: return "R16F";
    case RenderTarget::ColorFormat::RG16F: return "RG16F";
    case RenderTarget::ColorFormat::R32F: return "R32F";
    case RenderTarget::ColorFormat::RG32F: return "RG32F";
    }
    return "?";
}

/** @brief Spells one depth format for a report (see colourFormatText). */
const char* depthFormatText(const RenderTarget::DepthFormat format) noexcept
{
    switch (format) {
    case RenderTarget::DepthFormat::D16: return "D16";
    case RenderTarget::DepthFormat::D24: return "D24";
    case RenderTarget::DepthFormat::D32: return "D32";
    case RenderTarget::DepthFormat::D32F: return "D32F";
    }
    return "?";
}

/**
 * @brief Spells a transient shape for a report: its colour attachments, then its depth.
 *
 * @param shape The declared shape.
 * @return The formats, e.g. "[RGBA16F] + D24" or "[RGBA8, R8]".
 */
String shapeText(const TransientShape& shape)
{
    std::string text = "[";
    for (std::size_t index = 0; index < shape.colors.size(); ++index) {
        if (index != 0) {
            text += ", ";
        }
        text += colourFormatText(shape.colors[index]);
    }
    text += "]";
    if (shape.depth.has_value()) {
        text += " + ";
        text += depthFormatText(*shape.depth);
    }
    return toU8(text);
}

/**
 * @brief Spells the extent a declaration asks for (the frame's area when it asks for none).
 *
 * @param extent The declared extent, or nullopt for "the frame's area".
 * @return The size as digits, or the phrase the declaration's own contract uses.
 */
String extentText(const std::optional<Extent>& extent)
{
    if (!extent.has_value()) {
        return String(u8"the frame's area");
    }
    return toU8(std::to_string(extent->width) + "x" + std::to_string(extent->height));
}

} // namespace

std::vector<PlanProblem> validatePlan(const Plan& plan, std::span<const String> external_outputs)
{
    // THE WHOLE CHECK IS ONE PASS over the plan plus one pass over the names it publishes: no device, no
    // frame, no engine state, so a refused shape is reproducible in a test and in a bug report alike.
    std::vector<PlanProblem> problems;

    if (plan.passes.size() > kMaxPlanPasses) {
        problems.push_back(
            PlanProblem{ PlanProblemCode::TooManyPasses,
                         String(),
                         String(u8"the plan declares ") + digits(plan.passes.size()) + String(u8" passes; the limit is ") + digits(kMaxPlanPasses) });
    }

    // WHICH PASS ANSWERS WHICH NAME. Two maps, because two different questions are asked: a pass NAME is the
    // identity the diff uses (so it must be unique), while an OUTPUT name is what a consumer reads (so it is
    // the edge's producer). The first declaration of a name wins its slot (a later duplicate is reported
    // instead of replacing it), because the wiring edges have to point somewhere well defined even in a
    // refused plan - the report then names the duplicate, not a half-built graph.
    std::map<String, std::size_t> producer_of;
    std::map<String, std::size_t> published_by;
    // WHICH PASS DECLARED WHICH TRANSIENT IDENTITY (see the conflict check below): one map, because the second
    // declaration of an identity is the only thing that can contradict the first.
    std::map<String, std::size_t> transient_of;
    for (std::size_t index = 0; index < plan.passes.size(); ++index) {
        const PassDesc& pass = plan.passes[index];
        const String&   name = pass.name;
        // THE DECLARATION'S OWN SHAPE: `Target` is closed, so "two forms at once" is not a state it can hold - what
        // it CAN still state is a transient identity nobody could key (an empty String, the same emptiness
        // `EmptyPassName` reports one line above). `Output` has neither hole: its Kind says which promise is live.
        if (!pass.target.isValid()) {
            const bool transient = pass.target.isTransient();
            problems.push_back(PlanProblem{ PlanProblemCode::InvalidTarget,
                                            name,
                                            String(u8"pass '") + name +
                                                (transient
                                                     ? String(u8"' declares a transient target with no identity, so nothing "
                                                              u8"can key it: a transient names ONE target by a non-empty name")
                                                     : String(u8"' declares an explicit target with no RenderTarget, so nothing "
                                                              u8"can draw into it - state a target or use the window form")) });
        }
        // A KIND READS ITS OWN FIELDS. The values below are documented as belonging to one execution, so stating
        // one on the other kind is a declaration nothing consumes - refused here instead of being left to look like
        // a declaration at the call site (see DrawKind).
        //
        // `content` and `program` are NOT among them: each is ONE field with two readings by kind (a full-screen
        // pass reads `content` for the scene's LIGHT SET, and a Scene pass reads `program` as its per-command
        // override). The fields below are the ones the other execution truly never reads.
        if (pass.kind == DrawKind::Fullscreen) {
            if (pass.layer_mask != kAllLayers) {
                problems.push_back(PlanProblem{ PlanProblemCode::FieldUnusedByKind,
                                                name,
                                                String(u8"pass '") + name +
                                                    String(u8"' is a Fullscreen pass and states a layer mask; it draws "
                                                           u8"no content, so the mask would select nothing") });
            }
            // A TOPOLOGY OVERRIDE IS A CONTENT SWITCH: it reinterprets every command a Scene pass draws (see
            // PassRenderState::topology). A Fullscreen pass draws ONE triangle, so the override selects nothing -
            // and it is not harmless: the effective topology enters the pipeline key, so the full-screen pipeline
            // would be compiled for an assembly its three vertices never form.
            if (pass.state.topology.has_value()) {
                problems.push_back(PlanProblem{ PlanProblemCode::FieldUnusedByKind,
                                                name,
                                                String(u8"pass '") + name +
                                                    String(u8"' is a Fullscreen pass and states a topology override; it "
                                                           u8"draws one triangle, so the override would select nothing "
                                                           u8"while recompiling its pipeline") });
            }
            // A CULL OVERRIDE IS A CONTENT SWITCH: it drops the faces of the content geometry a Scene pass draws
            // (see PassRenderState::cullMode). A Fullscreen pass draws one generated triangle with no authored face,
            // so the override means nothing there - and it is not harmless: the triangle's winding is the backend's,
            // not the content's, so a cull mode on it can remove the whole picture.
            if (pass.state.cullMode.has_value()) {
                problems.push_back(PlanProblem{ PlanProblemCode::FieldUnusedByKind,
                                                name,
                                                String(u8"pass '") + name +
                                                    String(u8"' is a Fullscreen pass and states a cull-mode override; it "
                                                           u8"draws one generated triangle with no authored face, so the "
                                                           u8"override would select nothing") });
            }
        }
        if (name.empty()) {
            problems.push_back(PlanProblem{ PlanProblemCode::EmptyPassName,
                                            String(),
                                            String(u8"pass #") + digits(index) +
                                                String(u8" has no name; a plan identifies a pass by its name, so an unnamed pass "
                                                       u8"cannot be diffed against the shape it replaces") });
            continue;
        }
        if (!producer_of.emplace(name, index).second) {
            problems.push_back(PlanProblem{ PlanProblemCode::DuplicatePassName,
                                            name,
                                            String(u8"two passes answer the name '") + name +
                                                String(u8"'; one plan is one pass per name, so the diff has one node to update") });
        }
        const String& output = plan.passes[index].output.name();
        if (!output.empty()) {
            // Two publishers of one name is the compile's business (the latest publication serves the name);
            // for the EDGE it is enough that the name is served, so the first publisher answers it.
            published_by.emplace(output, index);
        }
        // ONE TRANSIENT IDENTITY IS ONE TARGET (`G1` / `G4`; see Target): the compile keys its table by identity, so two
        // declarations of one identity with two shapes would REPLACE the row - releasing the target the earlier pass
        // still draws into, every frame. The identity's definition ("shared with every pass declaring the same identity
        // and shape") implies the answer: a contradiction is refused where the whole plan is visible, not resolved by
        // "the last declaration wins". An identity's extent is part of the same fact (it is what the target is BUILT at).
        if (pass.target.isTransient() && pass.target.isValid()) {
            const auto declared = transient_of.emplace(pass.target.name(), index);
            if (!declared.second) {
                const PassDesc& first = plan.passes[declared.first->second];
                if (!detail::sameTransientTarget(first.target, pass.target)) {
                    const TransientShape shape       = pass.target.shape().value_or(TransientShape{});
                    const TransientShape first_shape = first.target.shape().value_or(TransientShape{});
                    problems.push_back(PlanProblem{
                        PlanProblemCode::TransientConflict,
                        name,
                        String(u8"pass '") + name + String(u8"' declares the transient target '") + pass.target.name() + String(u8"' with ") +
                            shapeText(shape) + String(u8" at ") + extentText(pass.target.extent()) + String(u8", but pass '") + first.name +
                            String(u8"' already declared it with ") + shapeText(first_shape) + String(u8" at ") +
                            extentText(first.target.extent()) +
                            String(u8": an identity names ONE target, so both declarations must state the same shape and "
                                   u8"extent - or each its own name") });
                }
            }
        }
    }

    // THE EDGES A PLAN CAN SEE WITHOUT AN ENGINE ARE THE NAMED ONES: a dependency is "this pass reads the
    // name that pass publishes", which is what the compile resolves. A target/image identity is a handle,
    // and "was it produced" is a fact of the frame, so the compile that resolves it judges it (see
    // validatePlan). Both walk the same PassDesc::inputs list, so no input is visible to one and not the
    // other.
    detail::PassScheduler  scheduler;
    std::vector<int>       orders;
    orders.reserve(plan.passes.size());
    for (const PassDesc& pass : plan.passes) {
        orders.push_back(pass.order.value_or(passStageOrder(pass.stage)));
    }
    scheduler.reset(orders);

    for (std::size_t consumer = 0; consumer < plan.passes.size(); ++consumer) {
        for (const ImageInput& input : plan.passes[consumer].inputs) {
            if (input.kind() != ImageInput::Kind::Name) {
                continue;
            }
            const String& name     = input.name();
            const auto    producer = published_by.find(name);
            if (producer == published_by.end()) {
                if (std::find(external_outputs.begin(), external_outputs.end(), name) == external_outputs.end()) {
                    problems.push_back(PlanProblem{ PlanProblemCode::UnknownInput,
                                                    plan.passes[consumer].name,
                                                    String(u8"pass '") + plan.passes[consumer].name + String(u8"' reads '") + name +
                                                        String(u8"', which no pass of the plan publishes and no host binding serves") });
                }
                continue;
            }
            // A pass reading its own output is the FEEDBACK pattern (read what you wrote), not a cycle: the
            // compile applies the same rule, so validation must not refuse what a frame can run.
            if (producer->second == consumer) {
                continue;
            }
            scheduler.addEdge(static_cast<std::uint32_t>(producer->second), static_cast<std::uint32_t>(consumer));
        }
    }

    const detail::PassSchedule& schedule = scheduler.schedule();
    for (const std::vector<std::uint32_t>& component : schedule.cycles) {
        String members;
        for (const std::uint32_t node : component) {
            if (!members.empty()) {
                members += String(u8", ");
            }
            members += plan.passes[node].name;
        }
        problems.push_back(PlanProblem{ PlanProblemCode::DependencyCycle,
                                        component.empty() ? String() : plan.passes[component.front()].name,
                                        String(u8"passes ") + members +
                                            String(u8" declare a dependency cycle (each reads what another publishes), which no "
                                                   u8"execution order can satisfy") });
    }

    return problems;
}

namespace detail
{

String planCodeText(PlanProblemCode code)
{
    switch (code) {
    case PlanProblemCode::EmptyPassName: return String(u8"empty-pass-name");
    case PlanProblemCode::DuplicatePassName: return String(u8"duplicate-pass-name");
    case PlanProblemCode::UnknownInput: return String(u8"unknown-input");
    case PlanProblemCode::DependencyCycle: return String(u8"dependency-cycle");
    case PlanProblemCode::TooManyPasses: return String(u8"too-many-passes");
    case PlanProblemCode::InvalidTarget: return String(u8"invalid-target");
    case PlanProblemCode::FieldUnusedByKind: return String(u8"field-unused-by-kind");
    case PlanProblemCode::TransientConflict: return String(u8"transient-conflict");
    }
    return String(u8"unknown");
}

} // namespace detail

String Plan::describe() const
{
    if (passes.empty()) {
        return String(u8"(empty plan)");
    }
    String text;
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const PassDesc& pass = passes[index];
        if (!text.empty()) {
            text += String(u8"\n");
        }
        text += String(u8"pass[") + digits(index) + String(u8"] name='") + pass.name + String(u8"' kind=") +
                (pass.kind == DrawKind::Fullscreen ? String(u8"Fullscreen") : String(u8"Scene")) + String(u8" order=") +
                digits(static_cast<std::size_t>(pass.order.value_or(passStageOrder(pass.stage)))) + String(u8" target=") +
                (pass.target.isExplicit() ? String(u8"explicit")
                                          : (pass.target.isTransient() ? String(u8"transient") : String(u8"window"))) +
                String(u8" inputs=[");
        for (std::size_t input = 0; input < pass.inputs.size(); ++input) {
            if (input != 0) {
                text += String(u8", ");
            }
            text += pass.inputs[input].description();
        }
        text += String(u8"] output=") + (pass.output.name().empty() ? String(u8"-") : pass.output.name());
    }
    return text;
}

VN_GRAPHICS_NS_END

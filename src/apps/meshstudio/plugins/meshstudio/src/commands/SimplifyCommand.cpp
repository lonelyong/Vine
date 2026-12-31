#include "SimplifyCommand.hpp"

#include <utility>

#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshEditSupport.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(SimplifyCommand, vn::appfw::Command)

vn::String SimplifyCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String SimplifyCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Reduce the triangle count of the current model");
}

vn::appfw::CommandRequirements SimplifyCommand::requirements() const
{
    return meshDocumentRequirements();
}

vn::appfw::CommandAvailability SimplifyCommand::availability(const vn::appfw::CommandAvailabilityContext& context) const
{
    return requireMeshFaces(context, requirements());
}

std::vector<vn::appfw::CommandParameterSet> SimplifyCommand::parameterSets() const
{
    using vn::appfw::CommandNumberBound;
    using vn::appfw::CommandNumberInterval;
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    const kit::SimplifyOptions defaults;

    CommandParameter ratio;
    ratio.name          = u8"ratio";
    ratio.kind          = CommandParameterKind::Double;
    ratio.default_value = CommandValue(defaults.ratio);
    ratio.label         = vn::appfw::translate("meshstudio", "Triangle ratio");
    ratio.description   = vn::appfw::translate("meshstudio", "Fraction of triangles to keep");
    // The numbers are the kit's, not a copy: `kit::simplify()` refuses a ratio outside that domain, and this declaration
    // states the same interval so the call is refused before the instance exists (appfw-command-constraints.md 2.10).
    ratio.constraint = CommandNumberInterval{ .lower = CommandNumberBound{ kit::kMinimumTriangleRatio, true },
                                              .upper = CommandNumberBound{ kit::kMaximumTriangleRatio, false } };

    CommandParameter boundary;
    boundary.name          = u8"boundary";
    boundary.kind          = CommandParameterKind::Choice;
    boundary.choices       = kit::simplifyBoundaryNames();
    boundary.default_value = CommandValue(kit::simplifyBoundaryName(defaults.boundary));
    boundary.label         = vn::appfw::translate("meshstudio", "Boundary");
    boundary.description   = vn::appfw::translate("meshstudio", "Let clustering move boundary vertices (free) or keep open-boundary vertices fixed (preserve)");

    set.parameters = { ratio, boundary };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SimplifyCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    kit::SimplifyOptions options;
    if (const auto ratio = context->arguments().value<double>(u8"ratio"); ratio.has_value()) {
        options.ratio = *ratio;
    }
    if (const auto boundary = context->arguments().value<vn::String>(u8"boundary"); boundary.has_value()) {
        if (const auto parsed = kit::simplifyBoundaryFromName(*boundary)) {
            options.boundary = *parsed;
        }
    }

    // The edit runs on an isolated working copy: the worker never touches the document's model, and the result is
    // installed on the application thread only when the document is still at the revision this copy was taken from.
    co_return co_await runMeshWorkerEdit(
      context, vn::appfw::translate("meshstudio", "Simplifying"),
      vn::appfw::translate("meshstudio", "Building the scene"),
      [options](vn::models::Model& working, vn::progress::ProgressRange range) {
          return kit::simplify(working, options, std::move(range));
      });
}

} // namespace meshstudio

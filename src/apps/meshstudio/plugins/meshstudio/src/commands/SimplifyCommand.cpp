#include "SimplifyCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

#include "ModelCommandSupport.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(SimplifyCommand, vn::appfw::Command)

vn::String SimplifyCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String SimplifyCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Simplify the current model");
}

vn::appfw::CommandRequirements SimplifyCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> SimplifyCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter ratio;
    ratio.name          = u8"ratio";
    ratio.kind          = CommandParameterKind::Double;
    ratio.default_value = CommandValue(0.5);
    ratio.description   = vn::appfw::translate("meshstudio", "Fraction of triangles to keep (0-1)");

    set.parameters = { ratio };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> SimplifyCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No model document is open"));
    }

    ops::SimplifyOptions options;
    if (const auto ratio = context->arguments().value<double>(u8"ratio"); ratio.has_value()) {
        options.ratio = *ratio;
    }
    if (!(options.ratio > 0.0) || options.ratio > 1.0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "The triangle ratio must be in (0, 1]"));
    }

    const ops::OperationResult result = ops::simplify(*document->model(), options);
    if (!result.implemented) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, result.message);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        // Nothing was reduced, so there is nothing to announce: marking the document dirty would claim an edit
        // that did not happen.
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    // The operation changed the model in place; announce it once (counts, dirty flag, view/panel refresh).
    document->commitChange();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::meshstudio

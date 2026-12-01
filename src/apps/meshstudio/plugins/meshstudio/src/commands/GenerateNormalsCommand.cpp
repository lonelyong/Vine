#include "GenerateNormalsCommand.hpp"

#include <vine/appfw/Translation.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

#include "ModelCommandSupport.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(GenerateNormalsCommand, vn::appfw::Command)

vn::String GenerateNormalsCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String GenerateNormalsCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Generate normals for the current model");
}

vn::appfw::CommandRequirements GenerateNormalsCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> GenerateNormalsCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter mode;
    mode.name          = u8"mode";
    mode.kind          = CommandParameterKind::Choice;
    mode.choices       = { u8"smooth", u8"flat" };
    mode.default_value = CommandValue(u8"smooth");
    mode.description   = vn::appfw::translate("meshstudio", "Normals across shared vertices (smooth) or per face (flat)");

    set.parameters = { mode };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> GenerateNormalsCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, vn::appfw::translate("meshstudio", "No model document is open"));
    }

    ops::NormalsOptions options;
    if (const auto mode = context->arguments().value<vn::String>(u8"mode"); mode.has_value()) {
        options.smooth = mode->as_std_u8str() != u8"flat";
    }

    const ops::OperationResult result = ops::generateNormals(*document->model(), options);
    if (!result.implemented) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable, result.message);
    }
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }
    if (!result.changed) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, result.message);
    }

    // The operation changed the model in place; announce it once (counts, dirty flag, view/panel refresh).
    document->commitChange();
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::meshstudio

#include "RenameNodeCommand.hpp"

#include <cstdint>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshCommandSupport.hpp"
#include "MeshDocument.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(RenameNodeCommand, vn::appfw::Command)

vn::String RenameNodeCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String RenameNodeCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Rename a node of the model");
}

vn::appfw::CommandRequirements RenameNodeCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(MeshDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> RenameNodeCommand::parameterSets() const
{
    using vn::appfw::CommandNumberBound;
    using vn::appfw::CommandNumberInterval;
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandTextConstraint;

    CommandParameter node;
    node.name          = u8"node";
    node.kind          = CommandParameterKind::Integer;
    node.position      = 0;
    node.required      = true;
    node.label         = vn::appfw::translate("meshstudio", "Node index");
    node.description   = vn::appfw::translate("meshstudio", "Index of the node to rename");
    node.constraint    = CommandNumberInterval{ .lower = CommandNumberBound{ 0.0, false } };

    CommandParameter name;
    name.name          = u8"name";
    name.kind          = CommandParameterKind::String;
    name.position      = 1;
    name.required      = true;
    name.label         = vn::appfw::translate("meshstudio", "New name");
    name.description   = vn::appfw::translate("meshstudio", "New name of the node");
    name.constraint    = CommandTextConstraint{ .min_length = 1 };

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();
    set.parameters  = { node, name };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> RenameNodeCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    MeshDocument* document = targetMeshDocument(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return noMeshDocument();
    }
    const auto node_value = context->arguments().value<int>(u8"node");
    const auto name       = context->arguments().value<vn::String>(u8"name");
    if (!node_value.has_value() || !name.has_value() || *node_value < 0) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "rename_node needs a node index and a name"));
    }

    MeshDocument::EditRequest request = document->beginEdit();
    if (request.model == nullptr) {
        co_return noMeshDocument();
    }
    co_return commitMeshEdit(*document, request,
                             kit::renameNode(*request.model, static_cast<std::uint32_t>(*node_value), *name));
}

} // namespace meshstudio

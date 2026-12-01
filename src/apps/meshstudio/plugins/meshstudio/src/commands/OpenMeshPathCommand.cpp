#include "OpenMeshPathCommand.hpp"

#include <filesystem>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshLoader.hpp>

#include "ModelPayload.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(OpenMeshPathCommand, vn::appfw::Command)

vn::String OpenMeshPathCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Model");
}

vn::String OpenMeshPathCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Open a mesh file from a path");
}

std::vector<vn::appfw::CommandParameterSet> OpenMeshPathCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::File;
    input.position    = 0;
    input.required    = true;
    input.description = vn::appfw::translate("meshstudio", "Input mesh file");
    // The picker offers exactly what the loader can read, from the loader's own table, so a filter cannot drift from
    // what is actually openable.
    for (const vn::String& extension : vn::meshio::MeshLoader::supportedExtensions()) {
        input.extensions.push_back(extension);
    }

    set.parameters = { input };
    return { set };
}

vn::async::Task<vn::appfw::CommandResult> OpenMeshPathCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The application is not ready"));
    }

    const auto input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "open_mesh needs an input path"));
    }

    MeshFilePayload payload;
    payload.file_path = std::filesystem::path(input->as_std_u8str());

    vn::appfw::Document* document = documents->open(&payload);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The opener could not read this file back"));
    }

    documents->setCurrent(document);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::meshstudio

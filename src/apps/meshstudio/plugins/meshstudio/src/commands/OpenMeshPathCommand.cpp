#include "OpenMeshPathCommand.hpp"

#include <filesystem>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshLoader.hpp>

#include "ModelFileStage.hpp"
#include "ModelPayload.hpp"
#include "ModelRead.hpp"

namespace meshstudio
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

std::vector<vn::appfw::CommandOutput> OpenMeshPathCommand::outputs() const
{
    vn::appfw::CommandOutput document;
    document.name  = u8"document";
    document.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    vn::appfw::CommandOutput type;
    type.name  = u8"type";
    type.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);

    return { document, type };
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

    // The open chain's one command shape (ModelFileStage.hpp): the read runs on a worker into the first stage of the
    // scale, and the document is created back on the application thread in the second (meshstudio.md 2.17).
    const std::filesystem::path path(input->as_std_u8str());
    co_return co_await readAndInstallModelFile(
        context, path, vn::appfw::translate("meshstudio", "Opening"), [documents](ModelFileReadResult&& read) -> vn::appfw::CommandResult {
            // The document door stays the opener: this payload carries the read result with the identity
            // `readModelFile()` computed, so no second parse and no second naming rule.
            LoadedModelPayload payload;
            payload.display_name = std::move(read.display_name);
            payload.source       = std::move(read.source);
            payload.model        = std::move(read.model);

            vn::appfw::Document* document = documents->open(&payload);
            if (document == nullptr) {
                return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                                vn::appfw::translate("meshstudio", "The model could not be opened"));
            }

            documents->setCurrent(document);

            // The result names what was created: the CLI renders these as `document: …` / `type: …`, and a parent
            // command reads them by name instead of walking the open set (appfw-command-arguments.md F15).
            vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
            done.setOutput(u8"document", vn::appfw::CommandValue(document->title()));
            done.setOutput(u8"type", vn::appfw::CommandValue(document->typeId()));
            return done;
        });
}

} // namespace meshstudio

#include "ReloadDocumentCommand.hpp"

#include <filesystem>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelDocument.hpp"
#include "ModelFileStage.hpp"
#include "ModelRead.hpp"

namespace meshstudio
{

VN_OBJECT_META_IMPL(ReloadDocumentCommand, vn::appfw::Command)

namespace
{

/// The one source scheme a model file opener produces (MeshStudioPlugin::registerDocumentSurface).
constexpr const char8_t* kFileScheme = u8"file";

} // namespace

vn::String ReloadDocumentCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Model");
}

vn::String ReloadDocumentCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Reload the current model from the file it was opened from");
}

vn::appfw::CommandRequirements ReloadDocumentCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

vn::async::Task<vn::appfw::CommandResult> ReloadDocumentCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No model document is open"));
    }

    const vn::appfw::DocumentSource source = document->source();
    if (!source.valid()) {
        // A memory-opened document is not broken: it has nowhere to read from (`P3`).
        co_return vn::appfw::CommandResult(
            vn::appfw::CommandStatus::NotApplicable,
            vn::appfw::translate("meshstudio", "This document was not opened from a file, so there is nothing to reload"));
    }
    if (source.scheme != kFileScheme) {
        // "Can this reader open it" is the reading rule's answer, stated here once; a scheme this build does not read
        // is a request it understands but cannot serve (`R1`).
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "This document's source cannot be read") +
                                               vn::String(u8": ") + source.scheme);
    }

    // Read first, install second: a failed read must leave the document exactly as it was (`C3`). The read is the
    // open chain's one command shape (ModelFileStage.hpp), so this command differs from `open_mesh` only in the
    // install below; `source()` was already copied into `path` on the application thread.
    const std::filesystem::path path = vn::appfw::fileSourcePath(source);
    co_return co_await readAndInstallModelFile(
        context, path, vn::appfw::translate("meshstudio", "Reload"), [document](ModelFileReadResult&& read) -> vn::appfw::CommandResult {
            // `adoptSourceModel()` announces the new content, and the views subscribed to it rebuild their scene and
            // draw a frame synchronously inside this block, so the bar is still moving while the picture is made.
            document->adoptSourceModel(std::move(read.model));
            return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
        });
}

} // namespace meshstudio

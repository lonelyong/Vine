#include "ExportCommand.hpp"

#include <filesystem>

#include <vine/appfw/Translation.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshFormat.hpp>

#include "ModelCommandSupport.hpp"
#include "ModelDocument.hpp"
#include "ops/MeshOperations.hpp"

namespace vn::meshstudio
{

VN_OBJECT_META_IMPL(ExportCommand, vn::appfw::Command)

vn::String ExportCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String ExportCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Export the current model to a file");
}

vn::appfw::CommandRequirements ExportCommand::requirements() const
{
    vn::appfw::CommandRequirements requirements;
    requirements.document_types = { vn::String(ModelDocument::kTypeId) };
    return requirements;
}

std::vector<vn::appfw::CommandParameterSet> ExportCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter output;
    output.name        = u8"output";
    output.kind        = CommandParameterKind::File;
    output.position    = 0;
    output.required    = true;
    output.description = vn::appfw::translate("meshstudio", "Output mesh file");

    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::Choice;
    format.choices     = ops::formatNames();
    format.description = vn::appfw::translate("meshstudio", "Output format (defaults to the output file's extension)");

    CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = CommandParameterKind::Choice;
    encoding.choices       = { u8"binary", u8"text" };
    encoding.default_value = CommandValue(u8"binary");
    encoding.description   = vn::appfw::translate("meshstudio", "Binary or text output");

    set.parameters = { output, format, encoding };
    return { set };
}

std::vector<vn::appfw::CommandOutput> ExportCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name = u8"output";
    written.kind = vn::appfw::CommandParameterKind::File;
    return { written };
}

vn::async::Task<vn::appfw::CommandResult> ExportCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    ModelDocument* document = targetModel(context);
    if (document == nullptr || document->model() == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                           vn::appfw::translate("meshstudio", "No model document is open"));
    }

    const vn::appfw::CommandArguments& args   = context->arguments();
    const auto                         output = args.value<vn::String>(u8"output");
    if (!output.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "export needs an output path"));
    }
    const std::filesystem::path path(output->as_std_u8str());

    vn::meshio::MeshFormat format = vn::meshio::MeshFormat::Unknown;
    if (const auto name = args.value<vn::String>(u8"format"); name.has_value()) {
        format = ops::formatFromName(*name);
    }
    else {
        format = vn::meshio::formatFromPath(path);
    }
    if (format == vn::meshio::MeshFormat::Unknown) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "Unknown output format"));
    }

    bool text = false;
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        text = encoding->as_std_u8str() == u8"text";
    }

    const vn::io::IoError error = ops::exportModel(*document->model(), path, format, text);
    if (error != vn::io::IoError::Ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::String(u8"could not write ") + ops::pathText(path) + vn::String(u8" (") +
                                               vn::String::fromUtf8(vn::io::ioErrorName(error)) + vn::String(u8")"));
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(ops::pathText(path)));
    co_return done;
}

} // namespace vn::meshstudio

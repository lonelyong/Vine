#include "BrepConvertCommand.hpp"

#include <filesystem>

#include <brepstudio/kit/Export.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshFormat.hpp>

namespace brepstudio
{

VN_OBJECT_META_IMPL(BrepConvertCommand, vn::appfw::Command)

vn::String BrepConvertCommand::group() const
{
    return vn::appfw::translate("brepstudio", "Document");
}

vn::String BrepConvertCommand::description() const
{
    return vn::appfw::translate("brepstudio", "Convert a B-rep file to a mesh file");
}

std::vector<vn::appfw::CommandParameterSet> BrepConvertCommand::parameterSets() const
{
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    CommandParameterSet set;
    set.is_default  = true;
    set.description = description();

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::File;
    input.position    = 0;
    input.required    = true;
    input.description = vn::appfw::translate("brepstudio", "Input B-rep file");

    CommandParameter output;
    output.name             = u8"output";
    output.kind             = CommandParameterKind::File;
    output.require_existing = false;
    output.position         = 1;
    output.required         = true;
    output.description      = vn::appfw::translate("brepstudio", "Output mesh file (created or overwritten)");

    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::Choice;
    format.choices     = kit::meshFormatNames();
    format.description = vn::appfw::translate("brepstudio", "Output format (defaults to the output file's extension)");

    CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = CommandParameterKind::Choice;
    encoding.choices       = { u8"binary", u8"text" };
    encoding.default_value = CommandValue(u8"binary");
    encoding.description   = vn::appfw::translate("brepstudio", "Binary or text output");

    set.parameters = { input, output, format, encoding };
    return { set };
}

std::vector<vn::appfw::CommandOutput> BrepConvertCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name  = u8"output";
    written.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::File);

    vn::appfw::CommandOutput format;
    format.name  = u8"format";
    format.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);
    return { written, format };
}

vn::async::Task<vn::appfw::CommandResult> BrepConvertCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("brepstudio", "The application is not ready"));
    }

    const vn::appfw::CommandArguments& args   = context->arguments();
    const vn::String                   input  = *args.value<vn::String>(u8"input");
    const vn::String                   output = *args.value<vn::String>(u8"output");

    kit::ConvertOptions options;
    options.input  = std::filesystem::path(input.as_std_u8str());
    options.output = std::filesystem::path(output.as_std_u8str());

    if (const auto format = args.value<vn::String>(u8"format"); format.has_value()) {
        // The Choice conversion already matched a declared spelling, so the name round-trips; a second "is it known"
        // branch here would be a second answer to the same question.
        options.format = kit::meshFormatFromName(*format);
    }
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        options.text = encoding->as_std_u8str() == u8"text";
    }

    // The format is the kit's own resolution rule, which `convertBrepFile()` applies too: asking it here lets the
    // command refuse a path with no format as a CALLER error before any work starts, and name the format it will write
    // even when the extension, not --format, chose it.
    const vn::meshio::MeshFormat resolved = kit::resolveMeshFormat(options);
    if (resolved == vn::meshio::MeshFormat::Unknown) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::InvalidArguments,
          vn::appfw::translate("brepstudio", "No output format: the output path names none; pass --format"));
    }
    // `text` can only come from the caller (the declared default is `binary`), so a format without a text variant is a
    // value the domain does not have, not a silent fallback.
    if (options.text && !vn::meshio::formatInfo(resolved).has_encoding) {
        co_return vn::appfw::CommandResult(
          vn::appfw::CommandStatus::InvalidArguments,
          vn::appfw::translate("brepstudio", "This format has no text variant") + vn::String(u8": ") +
            vn::String::fromUtf8(vn::meshio::formatName(resolved)));
    }

    const vn::appfw::OperationProgress progress = context->progress();
    const kit::ConvertResult          result   = kit::convertBrepFile(options, progress.range());
    if (!result.ok) {
        if (context->isCancelled()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled, result.reason);
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.reason);
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(vn::String(options.output.u8string())));
    done.setOutput(u8"format", vn::appfw::CommandValue(vn::String::fromUtf8(vn::meshio::formatName(resolved))));
    co_return done;
}

} // namespace brepstudio

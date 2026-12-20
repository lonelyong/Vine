#include "ConvertCommand.hpp"

#include <filesystem>

#include <vine/appfw/OperationProgress.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <meshstudio/kit/Operations.hpp>

namespace meshstudio
{

VN_OBJECT_META_IMPL(ConvertCommand, vn::appfw::Command)

vn::String ConvertCommand::group() const
{
    return vn::appfw::translate("meshstudio", "Mesh");
}

vn::String ConvertCommand::description() const
{
    return vn::appfw::translate("meshstudio", "Convert a mesh file to another format");
}

std::vector<vn::appfw::CommandParameterSet> ConvertCommand::parameterSets() const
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

    CommandParameter input;
    input.name        = u8"input";
    input.kind        = CommandParameterKind::File;
    input.position    = 0;
    input.required    = true;
    input.description = vn::appfw::translate("meshstudio", "Input mesh file");

    CommandParameter output;
    output.name             = u8"output";
    output.kind             = CommandParameterKind::File;
    output.require_existing = false;
    output.position         = 1;
    output.required         = true;
    output.description      = vn::appfw::translate("meshstudio", "Output mesh file (created or overwritten)");

    CommandParameter format;
    format.name        = u8"format";
    format.kind        = CommandParameterKind::Choice;
    format.choices     = kit::formatNames();
    format.description = vn::appfw::translate("meshstudio", "Output format (defaults to the output file's extension)");

    CommandParameter encoding;
    encoding.name          = u8"encoding";
    encoding.kind          = CommandParameterKind::Choice;
    encoding.choices       = { u8"binary", u8"text" };
    encoding.default_value = CommandValue(u8"binary");
    encoding.description   = vn::appfw::translate("meshstudio", "Binary or text output");

    CommandParameter simplify;
    simplify.name        = u8"simplify";
    simplify.kind        = CommandParameterKind::Double;
    simplify.description = vn::appfw::translate("meshstudio", "Simplify to this triangle ratio before writing");
    // One domain, defined by the kit: the ratio `kit::simplify()` accepts, stated here so the token is refused before
    // the composition starts (appfw-command-constraints.md 2.10).
    simplify.constraint = CommandNumberInterval{ .lower = CommandNumberBound{ kit::kMinimumTriangleRatio, true },
                                                 .upper = CommandNumberBound{ kit::kMaximumTriangleRatio, false } };

    CommandParameter normals;
    normals.name          = u8"normals";
    normals.kind          = CommandParameterKind::Choice;
    normals.choices       = { u8"none", u8"smooth", u8"flat" };
    normals.default_value = CommandValue(u8"none");
    normals.description   = vn::appfw::translate("meshstudio", "Normals to author before writing");

    set.parameters = { input, output, format, encoding, simplify, normals };
    return { set };
}

std::vector<vn::appfw::CommandOutput> ConvertCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name  = u8"output";
    written.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::File);

    // A Choice is not a valid output kind (an output has no set to choose from), so the resolved format is named as
    // text. It matters when `--format` is absent: the run then writes the format the OUTPUT EXTENSION named, and a
    // caller would otherwise learn the path but not what the bytes are (C4).
    vn::appfw::CommandOutput format;
    format.name  = u8"format";
    format.shape = vn::appfw::CommandShape::leaf(vn::appfw::CommandParameterKind::String);
    return { written, format };
}

vn::async::Task<vn::appfw::CommandResult> ConvertCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::appfw::translate("meshstudio", "The application is not ready"));
    }

    const vn::appfw::CommandArguments& args   = context->arguments();
    const vn::String                   input  = *args.value<vn::String>(u8"input");
    const vn::String                   output = *args.value<vn::String>(u8"output");

    kit::ConvertOptions options;
    options.input  = std::filesystem::path(input.as_std_u8str());
    options.output = std::filesystem::path(output.as_std_u8str());

    if (const auto format = args.value<vn::String>(u8"format"); format.has_value()) {
        // The Choice conversion already matched a declared spelling, so the name round-trips (`R9`); a second
        // "is it known" branch here would be a second answer to the same question.
        options.format = kit::formatFromName(*format);
    }
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        options.text = encoding->as_std_u8str() == u8"text";
    }

    // The format is the composition's own rule (`resolveFormat`), which the kit applies too: asking it here lets the
    // command refuse a path with no format as a CALLER error before any work starts (C4), and name the format it will
    // write even when the extension, not --format, chose it.
    const vn::meshio::MeshFormat resolved = kit::resolveFormat(options);
    if (resolved == vn::meshio::MeshFormat::Unknown) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "No output format: the output path names none; pass --format"));
    }
    // `text` can only come from the caller (the declared default is `binary`), so a format without a text variant is
    // a value the domain does not have, not a silent fallback (G4).
    if (options.text && !vn::meshio::formatInfo(resolved).has_encoding) {
        // The same shape ReloadDocumentCommand uses for a value appended to a translated sentence: the sentence is
        // the catalog's, the format name is data (formatQt is appfw-private and this module links the SDK only).
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "This format has no text variant") + vn::String(u8": ") +
                                               vn::String::fromUtf8(vn::meshio::formatName(resolved)));
    }
    // The two processing steps are optional and run in the operation's fixed order (simplify, then normals).
    if (const auto simplify = args.value<double>(u8"simplify"); simplify.has_value()) {
        options.simplify = *simplify;
    }
    if (const auto normals = args.value<vn::String>(u8"normals"); normals.has_value()) {
        const auto mode = normals->as_std_u8str();
        if (mode != u8"none") {
            kit::NormalsOptions normals_options;
            normals_options.smooth = mode != u8"flat";
            options.normals        = normals_options;
        }
    }
    // The conversion reports through this execution's scale when it has one; not LongRunning today, so the surface is
    // inert and the kit call runs unobserved - the same one code path either way.
    const vn::appfw::OperationProgress progress = context->progress();
    const kit::OperationResult         result   = kit::convert(options, progress.range());
    if (!result.ok) {
        // A stop is a status of the run, not a failure of the conversion: the command reads its OWN stop source after
        // the call (`C16`, the rule `SimplifyCommand` applies too), so a run the caller stopped answers `Cancelled` -
        // the CLI's exit 130 - instead of the `Failed` the kit's not-ok answer would otherwise become. A completed
        // conversion stays `Success` even when a stop arrived afterwards: `ok` says the file exists, and it does.
        if (context->isCancelled()) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled, result.message);
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(kit::pathText(options.output)));
    done.setOutput(u8"format", vn::appfw::CommandValue(vn::String::fromUtf8(vn::meshio::formatName(resolved))));
    co_return done;
}

} // namespace meshstudio

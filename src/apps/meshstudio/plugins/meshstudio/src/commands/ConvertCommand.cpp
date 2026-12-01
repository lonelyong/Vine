#include "ConvertCommand.hpp"

#include <filesystem>

#include <vine/appfw/Translation.hpp>

#include "ops/MeshOperations.hpp"

namespace vn::meshstudio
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
    output.name        = u8"output";
    output.kind        = CommandParameterKind::File;
    output.position    = 1;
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

    set.parameters = { input, output, format, encoding };
    return { set };
}

std::vector<vn::appfw::CommandOutput> ConvertCommand::outputs() const
{
    vn::appfw::CommandOutput written;
    written.name = u8"output";
    written.kind = vn::appfw::CommandParameterKind::File;
    return { written };
}

vn::async::Task<vn::appfw::CommandResult> ConvertCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    if (context == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("meshstudio", "The application is not ready"));
    }

    const vn::appfw::CommandArguments& args   = context->arguments();
    const auto                         input  = args.value<vn::String>(u8"input");
    const auto                         output = args.value<vn::String>(u8"output");
    if (!input.has_value() || !output.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                           vn::appfw::translate("meshstudio", "convert needs an input and an output path"));
    }

    ops::ConvertOptions options;
    options.input  = std::filesystem::path(input->as_std_u8str());
    options.output = std::filesystem::path(output->as_std_u8str());

    if (const auto format = args.value<vn::String>(u8"format"); format.has_value()) {
        options.format = ops::formatFromName(*format);
        if (options.format == vn::meshio::MeshFormat::Unknown) {
            co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments,
                                               vn::appfw::translate("meshstudio", "Unknown output format"));
        }
    }
    if (const auto encoding = args.value<vn::String>(u8"encoding"); encoding.has_value()) {
        options.text = encoding->as_std_u8str() == u8"text";
    }

    const ops::OperationResult result = ops::convert(options);
    if (!result.ok) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, result.message);
    }

    vn::appfw::CommandResult done(vn::appfw::CommandStatus::Success);
    done.setOutput(u8"output", vn::appfw::CommandValue(ops::pathText(options.output)));
    co_return done;
}

} // namespace vn::meshstudio

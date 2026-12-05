#include <meshstudio/kit/Operations.hpp>

#include <memory>
#include <vector>

#include <meshstudio/kit/GenerateNormalsOperation.hpp>
#include <meshstudio/kit/SimplifyOperation.hpp>

namespace meshstudio::kit
{

OperationResult convert(const ConvertOptions& options, const OperationContext& context)
{
    OperationResult result;
    if (options.input.empty() || options.output.empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"convert needs both an input and an output path");
        return result;
    }

    const vn::meshio::MeshFormat format = options.format != vn::meshio::MeshFormat::Unknown ? options.format : vn::meshio::formatFromPath(options.output);
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"no mesh format is named by the output path; pass --format");
        return result;
    }

    auto loaded = loadModel(options.input);
    if (!loaded) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not read ") + pathText(options.input) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return result;
    }

    vn::models::Model& model = *loaded.value();

    // The load is not observed (`MeshLoader` has no progress seam of its own), so the scale starts when it is done:
    // the processing chain reports in [0.1, 0.9] and the export completes it. A bar that jumped to 100% here and then
    // sat still while the file is written would be worse than a late start.
    context.report(0.1);

    std::vector<std::unique_ptr<Operation>> steps;
    if (options.simplify.has_value()) {
        SimplifyOptions simplify_options;
        simplify_options.ratio = *options.simplify;
        steps.push_back(std::make_unique<SimplifyOperation>(simplify_options));
    }
    if (options.normals.has_value()) {
        steps.push_back(std::make_unique<GenerateNormalsOperation>(*options.normals));
    }

    std::vector<const Operation*> borrowed;
    borrowed.reserve(steps.size());
    for (const std::unique_ptr<Operation>& step : steps) {
        borrowed.push_back(step.get());
    }

    OperationContext processing;
    processing.cancel = context.cancel;
    if (context.progress) {
        processing.progress = [outer = context.progress](double fraction) { outer(0.1 + fraction * 0.8); };
    }

    const OperationResult processed = runOperations(model, borrowed, processing);
    if (!processed.ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not process the model: ") + processed.message;
        return result;
    }
    if (processed.message == vn::String(u8"the operation was cancelled")) {
        result.ok      = false;
        result.changed = false;
        result.message = processed.message;
        return result;
    }
    context.report(0.9);

    const vn::io::IoError error = exportModel(model, options.output, format, options.text);
    if (error != vn::io::IoError::Ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") + vn::String::fromUtf8(vn::io::ioErrorName(error)) +
                         vn::String(u8")");
        return result;
    }

    context.report(1.0);
    result.ok = true;
    return result;
}

OperationResult convert(const ConvertOptions& options)
{
    return convert(options, OperationContext{});
}

} // namespace meshstudio::kit

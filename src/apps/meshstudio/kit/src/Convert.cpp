#include <vine/meshstudio/kit/Operations.hpp>

namespace vn::meshstudio::kit
{

OperationResult convert(const ConvertOptions& options)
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
    if (options.simplify.has_value()) {
        SimplifyOptions simplify_options;
        simplify_options.ratio     = *options.simplify;
        const OperationResult step = simplify(model, simplify_options);
        if (!step.ok) {
            result.ok      = false;
            result.changed = false;
            result.message = vn::String(u8"could not simplify the model: ") + step.message;
            return result;
        }
    }
    if (options.normals.has_value()) {
        const OperationResult step = generateNormals(model, *options.normals);
        if (!step.ok) {
            result.ok      = false;
            result.changed = false;
            result.message = vn::String(u8"could not generate normals: ") + step.message;
            return result;
        }
    }

    const vn::io::IoError error = exportModel(model, options.output, format, options.text);
    if (error != vn::io::IoError::Ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") + vn::String::fromUtf8(vn::io::ioErrorName(error)) +
                         vn::String(u8")");
        return result;
    }

    result.ok = true;
    return result;
}

} // namespace vn::meshstudio::kit

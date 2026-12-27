#include <meshstudio/kit/Operations.hpp>

#include <memory>
#include <utility>
#include <vector>

#include <vine/progress/ProgressScope.hpp>

#include <meshstudio/kit/GenerateNormalsOperation.hpp>
#include <meshstudio/kit/SimplifyOperation.hpp>

namespace meshstudio::kit
{

namespace
{

/// The one sentence a stopped conversion reports: the run's stop is the fact, and this is its diagnostic.
constexpr const char8_t kCancelledMessage[] = u8"the operation was cancelled";

} // namespace

vn::meshio::MeshFormat resolveFormat(const ConvertOptions& options)
{
    return options.format != vn::meshio::MeshFormat::Unknown ? options.format : vn::meshio::formatFromPath(options.output);
}

OperationResult convert(const ConvertOptions& options, vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (options.input.empty() || options.output.empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"convert needs both an input and an output path");
        return result;
    }

    const vn::meshio::MeshFormat format = resolveFormat(options);
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.ok      = false;
        result.changed = false;
        // The kit names the fact it knows (no format) and nothing about a command line: `pass --format` is the
        // command's vocabulary, and the command adds it (G2/G12).
        result.message = vn::String(u8"no mesh format is named by the output path");
        return result;
    }

    // The run is ONE scale in three bands: the load owns [0, 0.1] and reports REAL byte-level progress inside it, the
    // processing chain owns [0.1, 0.9], and the export owns the last [0.9, 1.0] - closed only after the write returned,
    // so a bar that reaches 100 % while bytes are still being written cannot happen.
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);

    auto loaded = loadModel(options.input, scope.next(0.1));
    if (!loaded) {
        result.ok      = false;
        result.changed = false;
        if (loaded.error() == vn::io::IoError::Cancelled) {
            result.message = vn::String(kCancelledMessage);
            return result;
        }
        result.message = vn::String(u8"could not read ") + pathText(options.input) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return result;
    }

    vn::models::Model& model = *loaded.value();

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

    const OperationResult processed = runOperations(model, borrowed, scope.next(0.8));
    if (!processed.ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not process the model: ") + processed.message;
        return result;
    }
    // The run's own stop, read from the scope this call opened over the caller's range - never from a step's message:
    // prose is data, not the fact (`G4`; ADR-2026-12-05 `D14` leaves cancellation to the stop source the caller owns,
    // and the range this function was handed is where it reaches the kit). A stop that arrived after the last pass
    // still leaves the chain incomplete, so the file is not written.
    if (scope.isCancelled()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(kCancelledMessage);
        return result;
    }

    const vn::io::IoError error = exportModel(model, options.output, format, options.text);
    scope.complete(); // the export band closes after the write returned, not before it
    if (error != vn::io::IoError::Ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") + vn::String::fromUtf8(vn::io::ioErrorName(error)) +
                         vn::String(u8")");
        return result;
    }

    result.ok      = true;
    result.changed = true;
    return result;
}

OperationResult convert(const ConvertOptions& options)
{
    return convert(options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit

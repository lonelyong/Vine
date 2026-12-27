#include <meshstudio/kit/Operations.hpp>

#include <type_traits>
#include <utility>

#include <vine/progress/ProgressScope.hpp>

namespace meshstudio::kit
{

namespace
{

/// The one sentence a stopped file job reports: the run's stop is the fact, and this is its diagnostic.
constexpr const char8_t kCancelledMessage[] = u8"the operation was cancelled";

/**
 * @brief Runs one file job: validate the target, load the model, optionally apply one operation and export it.
 *
 * @details
 * - One implementation for every headless file action, so the validation, cancellation boundary, progress bands and
 *   failure wording cannot drift between `convert`, `simplify` and `generate-normals`.
 * - A pure conversion has no operation: it gives the load `[0, 0.9]` and the export the last `0.1`. A processing job gives
 *   the load `[0, 0.1]`, the operation `[0.1, 0.9]` and the export the last `0.1`.
 *
 * @param options Input, output, format and encoding.
 * @param progress Caller's scale, consumed.
 * @param process Operation to apply between load and export; pass `nullptr` for a pure conversion.
 * @return `ok` when the file was written; otherwise the diagnostic naming what failed or that the run was stopped.
 */
template <typename Process>
OperationResult runFileJob(const MeshFileOptions& options, vn::progress::ProgressRange progress, Process&& process)
{
    OperationResult result;
    if (options.input.empty() || options.output.empty()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the file job needs both an input and an output path");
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

    constexpr bool kHasProcess = !std::is_same_v<std::decay_t<Process>, std::nullptr_t>;

    // The run is ONE scale: a pure conversion gives the load [0, 0.9] and the export the last 0.1; a processing job
    // gives the load [0, 0.1], the operation [0.1, 0.9] and the export the last 0.1 - closed only after the write
    // returned, so a bar that reaches 100 % while bytes are still being written cannot happen.
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);

    auto loaded = loadModel(options.input, scope.next(kHasProcess ? 0.1 : 0.9));
    if (!loaded) {
        result.ok      = false;
        result.changed = false;
        if (loaded.error() == vn::io::IoError::Cancelled || scope.isCancelled()) {
            result.message = vn::String(kCancelledMessage);
            return result;
        }
        result.message = vn::String(u8"could not read ") + pathText(options.input) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return result;
    }

    if constexpr (kHasProcess) {
        const OperationResult processed = process(*loaded.value(), scope.next(0.8));
        if (!processed.ok) {
            result.ok      = false;
            result.changed = false;
            if (scope.isCancelled()) {
                result.message = vn::String(kCancelledMessage);
                return result;
            }
            result.message = vn::String(u8"could not process the model: ") + processed.message;
            return result;
        }
    }

    // The run's own stop, read from the scope this call opened over the caller's range - never from a step's message:
    // prose is data, not the fact (`G4`; ADR-2026-12-05 `D14` leaves cancellation to the stop source the caller owns,
    // and the range this function was handed is where it reaches the kit). A stop that arrived after the read or the
    // operation still leaves the job incomplete, so the file is not written.
    if (scope.isCancelled()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(kCancelledMessage);
        return result;
    }

    const vn::io::IoError error = exportModel(*loaded.value(), options.output, format, options.text);
    scope.complete(); // the export band closes after the write returned, not before it
    if (error != vn::io::IoError::Ok) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(error)) + vn::String(u8")");
        return result;
    }

    result.ok      = true;
    result.changed = true;
    return result;
}

} // namespace

vn::meshio::MeshFormat resolveFormat(const MeshFileOptions& options)
{
    return options.format != vn::meshio::MeshFormat::Unknown ? options.format : vn::meshio::formatFromPath(options.output);
}

OperationResult convert(const MeshFileOptions& options, vn::progress::ProgressRange progress)
{
    return runFileJob(options, std::move(progress), nullptr);
}

OperationResult convert(const MeshFileOptions& options)
{
    return convert(options, vn::progress::ProgressRange{});
}

OperationResult simplifyFile(const MeshFileOptions& file, const SimplifyOptions& options, vn::progress::ProgressRange progress)
{
    return runFileJob(file, std::move(progress), [&options](vn::models::Model& model, vn::progress::ProgressRange range) {
        return simplify(model, options, std::move(range));
    });
}

OperationResult simplifyFile(const MeshFileOptions& file, const SimplifyOptions& options)
{
    return simplifyFile(file, options, vn::progress::ProgressRange{});
}

OperationResult generateNormalsFile(const MeshFileOptions& file, const GenerateNormalsOptions& options,
                                    vn::progress::ProgressRange progress)
{
    return runFileJob(file, std::move(progress), [&options](vn::models::Model& model, vn::progress::ProgressRange range) {
        return generateNormals(model, options, std::move(range));
    });
}

OperationResult generateNormalsFile(const MeshFileOptions& file, const GenerateNormalsOptions& options)
{
    return generateNormalsFile(file, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit

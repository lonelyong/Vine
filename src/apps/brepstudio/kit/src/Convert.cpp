#include <brepstudio/kit/Operations.hpp>

#include <utility>

#include <brepstudio/kit/Export.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace brepstudio::kit
{

namespace
{

/// The one sentence a stopped conversion reports: the stop is the fact, not a broken input.
constexpr const char8_t kCancelledMessage[] = u8"the operation was cancelled";

} // namespace

vn::meshio::MeshFormat resolveMeshFormat(const ConvertOptions& options)
{
    return options.format != vn::meshio::MeshFormat::Unknown ? options.format
                                                             : vn::meshio::formatFromPath(options.output);
}

ConvertResult convertBrepFile(const ConvertOptions& options, vn::progress::ProgressRange progress)
{
    ConvertResult result;
    if (options.input.empty() || options.output.empty()) {
        result.reason = vn::String(u8"convert needs both an input and an output path");
        return result;
    }

    const vn::meshio::MeshFormat format = resolveMeshFormat(options);
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.reason = vn::String(u8"no mesh format is named by the output path");
        return result;
    }

    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        result.reason = vn::String(kCancelledMessage);
        return result;
    }

    BrepFileReadResult read = readBrepFile(options.input, {}, scope.next(0.9));
    if (!read.ok()) {
        result.reason = scope.isCancelled() ? vn::String(kCancelledMessage) : std::move(read.reason);
        return result;
    }
    if (scope.isCancelled()) {
        result.reason = vn::String(kCancelledMessage);
        return result;
    }

    MeshExportOptions export_options;
    export_options.material_mode = options.material_mode;
    const MeshExportResult exported =
      exportMesh(*read.assembly, *read.display, options.output, format, options.text, export_options);
    scope.complete(); // the export band closes after the write returned, not before it
    if (!exported.ok) {
        result.reason = exported.reason;
        return result;
    }

    result.ok        = true;
    result.nodes     = exported.nodes;
    result.triangles = exported.triangles;
    return result;
}

} // namespace brepstudio::kit

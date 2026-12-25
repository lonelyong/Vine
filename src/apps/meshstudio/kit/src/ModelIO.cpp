#include <meshstudio/kit/Operations.hpp>

#include <utility>
#include <vector>

#include <vine/brep/Tessellation.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace meshstudio::kit
{

namespace
{

/// Share of a B-rep load's scale the file read owns before face tessellation starts; the rest belongs to conversion.
constexpr double kBrepReadShare = 0.4;

/**
 * @brief Reads a B-rep file into a mesh model, releasing the solid as soon as the faces are meshed.
 *
 * @details
 * - A fresh `BrepLoader` per read: its content cache dies with the call, and `clearCache()` drops the solid right
 *   after `tessellateToModel()` copied the face geometry into the mesh model - no `BrepShape` outlives the read
 *   (`meshstudio.md` 2.21).
 * - Progress is two bands of @p progress: the read owns `kBrepReadShare` and reports inside it through the range it
 *   is handed (OCCT's translation reports its own progress and observes the stop), the face tessellation owns the
 *   rest. The tessellation has no cancellation seam, so a stop is observed before the read, inside the translation
 *   and between the bands.
 *
 * @param input    File to read; `BrepLoader` selects the reader by its extension.
 * @param options  Deflection, angle and normal production for the per-face tessellation.
 * @param progress Portion of the caller's scale the read reports into, consumed.
 * @return The model, or the failure class: `Unsupported` without a backend, `NotFound` / `IoFailure` / `InvalidData`
 *         from the reader or from a file that produced no triangulated face, `Cancelled` when asked to stop.
 */
vn::io::Result<vn::brep::TessellatedModel> loadBrepModel(const std::filesystem::path& input,
                                                         const vn::brep::TessellationOptions& options,
                                                         vn::progress::ProgressRange progress)
{
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    vn::brep::TessellatedModel result;
    {
        vn::brepio::BrepLoader loader;
        auto                    loaded = loader.load(input, scope.next(kBrepReadShare));
        if (!loaded) {
            return loaded.error(); // `Cancelled` when the caller stopped the read
        }
        if (scope.isCancelled()) {
            return vn::io::IoError::Cancelled;
        }

        vn::progress::ProgressRange tessellation = scope.next(1.0 - kBrepReadShare);
        auto                        tessellated = vn::brep::tessellateToModel(*loaded.value(), options);
        loader.clearCache(); // the solid is no longer needed once the tessellation result owns the geometry
        tessellation.complete();
        if (tessellated == nullptr) {
            return vn::io::IoError::InvalidData;
        }
        result.model        = std::move(tessellated->model);
        result.topology_map = std::move(tessellated->topology_map);
    }
    return result;
}

} // namespace

vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    for (const vn::meshio::MeshFormat format : vn::meshio::allFormats()) {
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

vn::meshio::MeshFormat formatFromName(const vn::String& name)
{
    for (const vn::meshio::MeshFormat format : vn::meshio::allFormats()) {
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
}

vn::io::Result<vn::brep::TessellatedModel> loadModel(const std::filesystem::path& input, vn::progress::ProgressRange progress)
{
    return loadModel(input, vn::brep::TessellationOptions{}, std::move(progress));
}

vn::io::Result<vn::brep::TessellatedModel> loadModel(const std::filesystem::path& input,
                                                      const vn::brep::TessellationOptions& brep_tessellation,
                                                      vn::progress::ProgressRange progress)
{
    // The B-rep format table decides: `formatFromPath()` names a B-rep format whether or not this build has the
    // backend, and `loadBrepModel()` answers Unsupported when it does not - the same answer a mesh loader gives for a
    // format it cannot read. Mesh and B-rep suffixes do not overlap, so the two tables never compete.
    if (vn::brepio::formatFromPath(input) != vn::brepio::BrepFormat::Unknown) {
        return loadBrepModel(input, brep_tessellation, std::move(progress));
    }

    // The loader has the byte-level progress AND cancellation seam of its own now, so this is one pass-through: the
    // range is the loader's, and it is the first place a read reports anything finer than "done".
    vn::meshio::MeshLoader loader(loadOptions());
    auto                   loaded = loader.load(input, std::move(progress));
    if (!loaded) {
        return loaded.error();
    }
    vn::brep::TessellatedModel result;
    result.model = loaded.take();
    return result;
}

vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

} // namespace meshstudio::kit

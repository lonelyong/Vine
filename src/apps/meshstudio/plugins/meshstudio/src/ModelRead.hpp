#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <utility>

#include <meshstudio/kit/ModelDocumentPayload.hpp>
#include <meshstudio/kit/Operations.hpp>
#include <vine/Ptr.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

namespace meshstudio
{

/**
 * @brief Share of readModelFile()'s scale the loader owns; validation and normals own the rest.
 *
 * @details
 * - The loader is the slow half (`MeshLoader` reports its byte-level read and its build), so it takes the larger share;
 *   the fraction is an estimate, like every other split here (`meshstudio.md` N10).
 * - Same shape as meshio's `kReadShare` and appfw's `kWorkerStageShare`: one named share per level, so a
 *   reader can follow the nesting instead of guessing what `0.9` means.
 */
inline constexpr double kLoaderShare = 0.9;

/**
 * @brief Makes sure one mesh carries the smooth vertex normals the forward pipeline reads.
 *
 * @details
 * - A source of face normals only (STL) or no normals at all arrives without the per-vertex channel, and the forward
 *   content pipeline reads location 1 unconditionally - a missing channel is a pipeline the Vulkan backend refuses to
 *   build, not a shading preference.
 * - The normals are authored in place by `kit::smoothNormals()`, the one implementation of "a smooth normal": it does
 *   not change the index buffer, so the vertex and triangle counts the panels show stay what the file stated.
 * - The fill is idempotent and narrow: a mesh whose normal channel already matches its positions is left alone, and a
 *   mesh with no vertex or no face has nothing to derive a normal from.
 *
 * @param mesh Mesh to complete; borrowed and modified in place.
 */
inline void ensureSmoothNormals(vn::models::Mesh& mesh)
{
    const std::span<const vn::math::Vec3f> positions = mesh.positions();
    if (positions.empty() || mesh.normals().size() == positions.size()) {
        return;
    }
    if (mesh.triangleCount() == 0u) {
        return;
    }
    kit::smoothNormals(mesh);
}

/**
 * @brief Applies the viewer's acceptance rule to a model: it must draw triangles, and it must carry normals.
 *
 * @details
 * - Two facts make a model viewable, and they live here once: at least one entry draws triangles (a point cloud, a
 *   `LineMesh` edge chunk alone or a b-rep with no tessellated face has nothing the viewer draws), and every mesh
 *   that carries no normal channel gets one (`ensureSmoothNormals`).
 * - The triangle test asks the mesh's own `triangleCount()`, the same answer the document totals and the row counts
 *   use (`meshTriangleCount()`), so a `QuadMesh` or `MixedMesh` is accepted through the same rule as a
 *   `TriangleMesh` instead of a shape-type list drifting beside the geometry rule (`G1`).
 * - Every door into a `ModelDocument` calls it - the file read, the file payload, the in-memory mesh payload and the
 *   already-read payload - so a payload producer cannot hand the document a model the viewer cannot draw, whatever it
 *   read the model from (`G1`, `G4`).
 * - It is idempotent: a model a read already prepared passes through a door unchanged, so applying it twice costs a
 *   scan and never authors a second set of normals.
 *
 * @param model The model to inspect and complete; borrowed and modified in place.
 * @return Nothing when the model is accepted; otherwise the sentence that says why the viewer refuses it.
 */
inline std::optional<vn::String> prepareModelForViewer(vn::models::Model& model)
{
    bool draws_triangles = false;
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (entry.mesh != nullptr && entry.mesh->triangleCount() > 0u) {
            draws_triangles = true;
            break;
        }
    }
    if (!draws_triangles) {
        return vn::String(u8"holds no triangle mesh");
    }

    for (const vn::models::Model::Entry& entry : model.meshes()) {
        if (entry.mesh != nullptr) {
            ensureSmoothNormals(*entry.mesh);
        }
    }
    return std::nullopt;
}

/**
 * @brief What one model file read produced: the model with the identity a document needs, or why there is none.
 *
 * @details
 * - The `model` type's format reads (`MeshStudioPlugin::registerDocumentSurface`) and `reload_document` call
 *   `readModelFile()`, so "what a model file becomes" has a single answer (`meshstudio-reload.md` 2.3).
 * - `display_name` and `source` are the document's identity, computed by the reader (the file name, and the `file`
 *   scheme with the path) because the reader is what knows the file. A command that reads on a worker therefore needs
 *   no second naming rule when it builds the document back on the application thread.
 * - `reason` is a DIAGNOSTIC (English, never translated): the opener writes it to the log and a command puts it in the
 *   `Failed` message, so a refusal travels with its result instead of existing only in a log line.
 * - The two fields are exclusive: a non-null `model` means the read succeeded (`reason` is empty), otherwise `reason`
 *   states why not, and the identity fields are empty.
 */
struct ModelFileReadResult {
    /// The read model, or null when the read was refused or cancelled.
    vn::sptr<vn::models::Model> model;
    /// Optional topology-map sidecar paired with @ref model (B-rep sources only).
    vn::sptr<const vn::brep::TopologyMap> topology_map;
    /// The document's display name; the file name on success.
    vn::String display_name;
    /// The document's source (`file` scheme plus the path); empty when the read did not succeed.
    vn::appfw::DocumentSource source;
    /// Why there is no model; empty on success.
    vn::String reason;
};

/**
 * @brief Reads a model file and applies the viewer's read rules, reporting into @p progress.
 *
 * @details
 * - One rule, not two: this is `kit::loadModel` (structure kept, scaling disabled) followed by `prepareModelForViewer`,
 *   so a file that becomes a document is accepted and normal-complete whichever door opened it.
 * - @p brep_tessellation is the precision a B-rep input (STEP, IGES, B-rep) is meshed with - read from the
 *   configuration before the open, so the user states it first (`meshstudio.md` 2.21). A mesh file ignores it, and
 *   the BrepShape is released as soon as the face meshes exist (`kit::loadModel`).
 * - The read is one scale in two bands: the loader owns `kLoaderShare` (its own byte-level read and per-mesh build),
 *   validation and normal authoring own the rest. A cancelled run stops at the band boundary the loader reports through
 *   the same range.
 * - A fresh loader per call: its content cache is not thread-safe and a long-lived one would retain every model
 *   it read, while a document-reader read is a click (`G10`).
 * - It knows files and models; it knows no document, view or command. The normal fill is `kit::smoothNormals()` - this
 *   function decides WHEN, never HOW.
 *
 * @param path              The file to read.
 * @param brep_tessellation Deflection, angle and normal production for a B-rep input; ignored by a mesh format.
 * @param progress          Portion of the caller's scale this read reports into, consumed by the call; empty = unobserved.
 * @return The model and its identity, or the sentence that says why there is none.
 */
inline ModelFileReadResult readModelFile(const std::filesystem::path& path,
                                         const vn::brep::TessellationOptions& brep_tessellation,
                                         vn::progress::ProgressRange progress)
{
    ModelFileReadResult read;
    if (path.empty()) {
        read.reason = vn::String(u8"no file was named");
        return read;
    }

    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        read.reason = vn::String(u8"the operation was cancelled");
        return read;
    }

    auto loaded = kit::loadModel(path, brep_tessellation, scope.next(kLoaderShare));
    if (!loaded) {
        if (loaded.error() == vn::io::IoError::Cancelled) {
            read.reason = vn::String(u8"the operation was cancelled");
            return read;
        }
        read.reason = vn::String(u8"could not read ") + kit::pathText(path) + vn::String(u8" (") +
                      vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return read;
    }
    auto loaded_model = loaded.take();
    auto model        = std::move(loaded_model.model);

    // The viewer's own work (validation and normal authoring) is the remaining band; the plain range reports it when it
    // goes out of scope, so a refusal below still accounts for the phase it entered.
    vn::progress::ProgressRange tail = scope.next(1.0 - kLoaderShare);

    // The stop is honoured before the last phase: authoring normals over a model the caller will discard is work nobody
    // asked for.
    if (scope.isCancelled()) {
        read.reason = vn::String(u8"the operation was cancelled");
        return read;
    }
    if (const auto rejection = prepareModelForViewer(*model)) {
        read.reason = kit::pathText(path) + vn::String(u8" ") + *rejection;
        return read;
    }

    // The name is the file name, and the source (`file` plus the path) is what a reload reads again
    // (`meshstudio-reload.md` 2.2). The pair comes from the framework so both products spell a file source once.
    read.display_name = vn::String::fromLocal8Bit(path.filename().string().c_str());
    read.source       = vn::appfw::fileSource(path);
    read.model        = std::move(model);
    read.topology_map = std::move(loaded_model.topology_map);
    return read;
}

/**
 * @brief readModelFile() with the default B-rep tessellation options and nothing observing it.
 *
 * @param path     The file to read.
 * @param progress Portion of the caller's scale this read reports into, consumed by the call; empty = unobserved.
 * @return The model and its identity, or the sentence that says why there is none.
 */
inline ModelFileReadResult readModelFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    return readModelFile(path, vn::brep::TessellationOptions{}, std::move(progress));
}

/**
 * @brief readModelFile() with nothing observing it.
 *
 * @param path The file to read.
 * @return The model and its identity, or the sentence that says why there is none.
 */
inline ModelFileReadResult readModelFile(const std::filesystem::path& path)
{
    return readModelFile(path, vn::progress::ProgressRange{});
}

/**
 * @brief Reads one file-format source and packages the result as the `model` type's kit payload.
 *
 * @details
 * - This is the single format-`read` implementation: both the meshio formats and the STEP format turn a file source
 *   into the kit payload through this call, so "a model file becomes a payload" has one spelling and one log policy
 *   (`meshstudio.md` 2.17, 2.21). The payload carries the paired model/topology-map result; a refusal logs the read
 *   diagnostic and returns null so the shell reports that no format accepted the source.
 * - The source must be a `file` source; another scheme is refused before any reader is resolved.
 *
 * @param source            Document source to read.
 * @param brep_tessellation Precision a B-rep input is meshed with; ignored by mesh formats.
 * @param progress          Portion of the caller's progress scale; consumed by the call.
 * @return The kit payload, or null when the source is unreadable or the read succeeded with no model.
 */
inline std::unique_ptr<vn::Object> readModelFormatPayload(const vn::appfw::DocumentSource& source,
                                                          const vn::brep::TessellationOptions& brep_tessellation,
                                                          vn::progress::ProgressRange progress)
{
    if (!vn::appfw::isFileSource(source)) {
        VN_LOGW("meshstudio: a model format reads file: sources only");
        return nullptr;
    }

    ModelFileReadResult read = readModelFile(vn::appfw::fileSourcePath(source), brep_tessellation, std::move(progress));
    if (read.model == nullptr) {
        VN_LOGW("meshstudio: {}", read.reason.as_std_str());
        return nullptr;
    }

    auto payload          = std::make_unique<meshstudio::kit::ModelDocumentPayload>();
    payload->display_name = std::move(read.display_name);
    payload->model        = std::move(read.model);
    payload->topology_map = std::move(read.topology_map);
    return payload;
}

/**
 * @brief readModelFormatPayload() with default B-rep tessellation options.
 *
 * @param source   Document source to read.
 * @param progress Portion of the caller's progress scale; consumed by the call.
 * @return The kit payload, or null on refusal.
 */
inline std::unique_ptr<vn::Object> readModelFormatPayload(const vn::appfw::DocumentSource& source,
                                                          vn::progress::ProgressRange progress)
{
    return readModelFormatPayload(source, vn::brep::TessellationOptions{}, std::move(progress));
}

} // namespace meshstudio

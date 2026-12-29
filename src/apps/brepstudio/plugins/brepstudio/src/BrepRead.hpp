#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "BrepDisplayDiagnostics.hpp"
#include "BrepDisplayOptions.hpp"

namespace brepstudio
{

/**
 * @brief Logs one successful read: display size, tessellation options, elapsed time and the model's world bounds.
 *
 * @details
 * - The bounds are the union of every mesh entry's local position box placed by the accumulated node transforms -
 *   the extent view fitting and the shadow camera see, so a corrupted node shows up here before any view exists.
 * - A box that is non-finite or beyond @ref kCorruptDisplayCoordinate is reported at warning level as well as the
 *   informational summary. The walk is O(vertices) and runs on the worker thread that read the file (logging is
 *   thread-safe).
 *
 * @param display_name Display name of the read.
 * @param display      Tessellated display projection to summarise; borrowed.
 * @param options      Tessellation options the projection was built with.
 * @param elapsed_ms   Time the read took, in milliseconds.
 */
inline void logBrepReadSummary(const vn::String& display_name, const vn::brep::TessellatedAssembly& display,
                               const vn::brep::TessellationOptions& options, const long long elapsed_ms)
{
    if (display.model == nullptr) {
        return;
    }
    const vn::models::Model&                        model   = *display.model;
    const std::span<const vn::models::Model::Node>  nodes   = model.nodes();
    const std::span<const vn::models::Model::Entry> entries = model.meshes();

    std::size_t vertices  = 0;
    std::size_t triangles = 0;
    std::size_t segments  = 0;
    for (const vn::models::Model::Entry& entry : entries) {
        if (entry.mesh != nullptr) {
            vertices += entry.mesh->vertexCount();
            triangles += entry.mesh->triangleCount();
            segments += entry.mesh->segmentCount();
        }
    }

    // Local box per entry (built once; repeated placements share an entry), placed by the accumulated node
    // transforms. Nodes are walked from the root; `visited` guards a malformed or cyclic node table.
    std::vector<vn::geom::spatial::Aabbd> entry_boxes(entries.size(), vn::geom::spatial::Aabbd::empty());
    std::vector<bool>                     entry_box_ready(entries.size(), false);
    vn::geom::spatial::Aabbd              bounds        = vn::geom::spatial::Aabbd::empty();
    std::size_t                           placed_nodes  = 0;

    struct PendingNode
    {
        std::uint32_t   node;
        vn::math::Mat4d parent;
    };
    std::vector<PendingNode> pending;
    std::vector<bool>        visited(nodes.size(), false);
    if (model.root() < nodes.size()) {
        pending.push_back(PendingNode{ model.root(), vn::math::Mat4d{} });
    }
    while (!pending.empty()) {
        const PendingNode item = pending.back();
        pending.pop_back();
        if (item.node >= nodes.size() || visited[item.node]) {
            continue;
        }
        visited[item.node] = true;
        ++placed_nodes;
        const vn::models::Model::Node& node  = nodes[item.node];
        const vn::math::Mat4d          world = item.parent * node.transform;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= entries.size() || entries[entry_index].mesh == nullptr) {
                continue;
            }
            if (!entry_box_ready[entry_index]) {
                vn::geom::spatial::Aabbd box = vn::geom::spatial::Aabbd::empty();
                for (const vn::math::Vec3f& point : entries[entry_index].mesh->positions()) {
                    box.expandBy(vn::math::Vec3d(static_cast<double>(point.x), static_cast<double>(point.y),
                                                 static_cast<double>(point.z)));
                }
                entry_boxes[entry_index]      = box;
                entry_box_ready[entry_index] = true;
            }
            if (entry_boxes[entry_index].isValid()) {
                bounds.expandBy(entry_boxes[entry_index].transformed(world));
            }
        }
        for (const std::uint32_t child : node.children) {
            pending.push_back(PendingNode{ child, world });
        }
    }

    VN_LOGI("brepstudio: read '{}' in {} ms (deflection {}, angle {}): {} nodes, {} entries, {} vertices, {} triangles, "
            "{} segments; bounds {}",
            display_name.as_std_str(), elapsed_ms, options.deflection, options.angle, placed_nodes, entries.size(),
            vertices, triangles, segments, brepBoundsText(bounds));
    if (brepDisplayBoundsLookCorrupt(bounds)) {
        VN_LOGW("brepstudio: the display bounds of '{}' look corrupt (non-finite or beyond {}): a tessellated vertex "
                "is garbage, so view fitting and the shadow camera will fail",
                display_name.as_std_str(), kCorruptDisplayCoordinate);
    }
}

/**
 * @brief Reads one `file` source into the kit's `brep` document payload.
 *
 * @details
 * - This is the single format-`read` implementation for STEP, IGES and BREP formats. A non-file source is refused
 *   before a reader is resolved; a failed read logs the kit's diagnostic and returns null so DocumentManager reports
 *   that no format accepted the source. The payload carries the exact options used for its projection so the opener
 *   and later edit/reload paths keep the same tessellation precision.
 *
 * @param source     Document source to read.
 * @param options    Display tessellation options.
 * @param progress   Portion of the caller's progress scale, consumed by the call.
 * @return The kit payload, or null when the source is not a readable file or produced no model.
 */
inline std::unique_ptr<vn::Object> readBrepFormatPayload(const vn::appfw::DocumentSource& source,
                                                         const vn::brep::TessellationOptions& options,
                                                         vn::progress::ProgressRange progress)
{
    if (!vn::appfw::isFileSource(source)) {
        VN_LOGW("brepstudio: a B-rep format reads file: sources only");
        return nullptr;
    }
    const auto read_started = std::chrono::steady_clock::now();
    brepstudio::kit::BrepFileReadResult read =
      brepstudio::kit::readBrepFile(vn::appfw::fileSourcePath(source), options, std::move(progress));
    const long long read_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - read_started).count();
    if (!read.ok()) {
        VN_LOGW("brepstudio: {}", read.reason.as_std_str());
        return nullptr;
    }

    auto payload                  = std::make_unique<brepstudio::kit::BrepDocumentPayload>();
    payload->display_name         = std::move(read.display_name);
    payload->assembly             = std::move(read.assembly);
    payload->display              = std::move(read.display);
    payload->tessellation_options = options;
    if (payload->display != nullptr) {
        logBrepReadSummary(payload->display_name, *payload->display, options, read_ms);
    }
    return payload;
}

/**
 * @brief Writes one B-rep content payload to a file source through the product's format contract.
 *
 * @details
 * - The payload is the same `BrepDocumentPayload` the opener accepts; only its immutable assembly snapshot is written.
 *   A non-file source, a payload without an assembly or a writer refusal returns false and logs the error.
 *
 * @param content Content payload supplied by the document type; borrowed.
 * @param source  Target document source; must be a file source.
 * @param format  B-rep format the registered format writes.
 * @return true when the source now holds the written assembly; false otherwise.
 */
inline bool writeBrepFormatPayload(const vn::Object& content, const vn::appfw::DocumentSource& source,
                                   const vn::brepio::BrepFormat format)
{
    if (!vn::appfw::isFileSource(source)) {
        VN_LOGW("brepstudio: a B-rep format writes file: sources only");
        return false;
    }
    const auto* payload = vn::obj_cast<brepstudio::kit::BrepDocumentPayload>(&content);
    if (payload == nullptr || payload->assembly == nullptr) {
        VN_LOGW("brepstudio: the document content holds no B-rep source to write");
        return false;
    }
    const vn::io::IoError error =
      vn::brepio::BrepExporter().exportAssembly(*payload->assembly, format, vn::appfw::fileSourcePath(source));
    if (error != vn::io::IoError::Ok) {
        VN_LOGW("brepstudio: writing {} failed: {}", vn::brepio::formatName(format), vn::io::ioErrorName(error));
        return false;
    }
    return true;
}

/**
 * @brief Builds the format registrations of the `brep` document type.
 *
 * @details
 * - One registration per B-rep format (`step`, `iges`, `brep`), all bound to the same read function and display read
 *   parameters. Each declares `deflection` / `angle` read parameters, a `read_defaults` provider reading the product
 *   configuration on the application thread, and a `read` callback that uses only the canonical read values (never
 *   config). `step` also registers the source writer (shared assembly/part definitions, names, occurrences and body
 *   shapes); `iges` and `brep` stay readable-only because their single-shape writer cannot carry the edited product
 *   graph. A build without the backend registers none, matching `BrepLoader::supportedExtensions()` so the file
 *   picker never offers a file this build would refuse.
 *
 * @param type_id Document type id the formats belong to.
 * @param config  Configuration manager read for the runtime read defaults; borrowed and must outlive the registered
 *                format readers; null answers the tessellation defaults.
 * @return The format registrations to hand to `DocumentManager::registerFormat()`.
 */
inline std::vector<vn::appfw::DocumentFormatRegistration> brepFormatRegistrations(
  const vn::String& type_id, const vn::appfw::ConfigManager* config)
{
    std::vector<vn::appfw::DocumentFormatRegistration> formats;
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        return formats;
    }

    const auto make_format = [&](const char8_t* name, std::vector<vn::String> extensions,
                                 const bool writable) {
        vn::appfw::DocumentFormatRegistration format;
        format.type_id         = type_id;
        format.name            = name;
        format.extensions      = std::move(extensions);
        format.read_parameters = brepReadParameters();
        format.read_defaults   = [config] { return brepReadDefaults(config); };
        format.read            = [](const vn::appfw::DocumentSource& source,
                         const vn::appfw::CommandArguments& read_values,
                         vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
            return readBrepFormatPayload(source, brepTessellationOptions(read_values), std::move(progress));
        };
        if (writable) {
            format.write = [](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
                return writeBrepFormatPayload(content, source, vn::brepio::BrepFormat::Step);
            };
        }
        return format;
    };

    formats.push_back(make_format(u8"step", { vn::String(u8"stp"), vn::String(u8"step") }, true));
    formats.push_back(make_format(u8"iges", { vn::String(u8"igs"), vn::String(u8"iges") }, false));
    formats.push_back(make_format(u8"brep", { vn::String(u8"brep") }, false));
    return formats;
}

} // namespace brepstudio

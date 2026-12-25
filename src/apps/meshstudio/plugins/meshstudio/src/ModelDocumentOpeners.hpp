#pragma once

#include <memory>

#include <meshstudio/kit/ModelDocumentPayload.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelDocument.hpp"
#include "ModelPayloads.hpp"
#include "ModelRead.hpp"

namespace meshstudio
{

namespace detail
{

/**
 * @brief Answers a door's refusal: one log line and no document, so another opener can still take the payload.
 *
 * @details
 * - The reason is a DIAGNOSTIC (English, never translated): the log is where a refusal is investigated, and the
 *   command half carries the same sentence in its `Failed` result.
 * - A payload the viewer cannot draw produces the same answer a payload with no model produces - no document - and
 *   `DocumentManager::open()` then reports that no opener took it.
 *
 * @param reason What the viewer refuses about the model.
 * @return An empty pointer, always.
 */
inline std::unique_ptr<vn::appfw::Document> rejectModel(const vn::String& reason)
{
    VN_LOGW("meshstudio: {}", reason.as_std_str());
    return nullptr;
}

} // namespace detail

/**
 * @brief Turns an in-memory mesh payload into a model document.
 *
 * @details
 * - This is the same question the file door answers, asked of content that never touched the file system: the
 *   forward pipeline reads location 1 (the vertex normals) unconditionally, and a program-built mesh (the kind
 *   `open_test_model` makes) often has none - a missing channel is a pipeline the Vulkan backend refuses to build
 *   (`VUID-VkGraphicsPipelineCreateInfo-Input-07904`), not a shading preference.
 * - The fill is still `kit::smoothNormals()`, the one implementation of "a smooth normal"; this door only decides
 *   WHEN it is needed (`ensureSmoothNormals()`) and whether the payload may enter the document at all.
 * - The payload's own type already guarantees the one fact this door cannot check - it IS a triangle mesh, which is
 *   what the viewer draws - so the normal channel is the only rule left to apply.
 *
 * @param payload The mesh and its display name; borrowed for the call.
 * @return The new document (the caller owns it); empty when the payload carries no mesh, so another opener can still
 *         take it.
 */
inline std::unique_ptr<vn::appfw::Document> openMeshPayload(const MeshPayload& payload)
{
    if (payload.mesh == nullptr) {
        return nullptr;
    }
    ensureSmoothNormals(*payload.mesh);
    return std::make_unique<ModelDocument>(payload.name, payload.mesh);
}

/**
 * @brief Reads a mesh file payload into a model document.
 *
 * @details
 * - This is the OPENER, so reading is its decision (`appfw-document-model.md` 5.1); whoever builds the payload only
 *   has to say where the file is. It has the same shape as the in-memory door and differs in one place: it actually
 *   calls the format loader.
 * - The reading rule is not in this layer: `readModelFile()` is the one it shares with the `model` type's
 *   registered formats, and this door only turns the result into a document.
 *
 * @param payload The file path to read; borrowed for the call.
 * @return The new document (the caller owns it); empty when the file cannot be read, or what it holds is not a
 *         triangle mesh (the reason is logged).
 */
inline std::unique_ptr<vn::appfw::Document> openMeshFilePayload(const MeshFilePayload& payload)
{
    const ModelFileReadResult read = readModelFile(payload.file_path);
    if (read.model == nullptr) {
        return detail::rejectModel(read.reason);
    }

    // The name and the source were computed by the read (it knows the file); the door only turns the result into a
    // document.
    return std::make_unique<ModelDocument>(read.display_name, read.source, read.model, read.topology_map);
}

/**
 * @brief Turns an already-read model payload into a document (the application-thread half of a command).
 *
 * @details
 * - Reading, validation and normal authoring already happened (`readModelFile()`, on a worker), but any producer can
 *   build this payload, so the document door applies the SAME acceptance rule once more
 *   (`prepareModelForViewer()`): whether a model may enter the viewer is the door's answer, not the producer's
 *   declaration (`G1`, `G4`). The rule is idempotent, so a read model passes through the door unchanged.
 * - The opener is still the ONLY place a document is built, so moving a read onto a worker adds no second answer to
 *   "how does a model become a `ModelDocument`".
 * - A payload with no model, or a model the viewer refuses, answers nullptr (the reason is logged) so another opener
 *   can still take it; an empty `source` means the model has no origin.
 *
 * @param payload The model and the document identity; borrowed for the call.
 * @return The new document (the caller owns it), or an empty pointer.
 */
inline std::unique_ptr<vn::appfw::Document> openLoadedModelPayload(const LoadedModelPayload& payload)
{
    if (payload.model == nullptr) {
        return nullptr;
    }
    if (const auto rejection = prepareModelForViewer(*payload.model)) {
        return detail::rejectModel(vn::String(u8"the loaded model ") + *rejection);
    }
    return std::make_unique<ModelDocument>(payload.display_name, payload.source, payload.model, payload.topology_map);
}

/**
 * @brief Turns the kit's content payload into a model document (the public creation entry, `meshstudio.md` 2.20).
 *
 * @details
 * - The opener is the one door a `model` document is built through: a plugin that fills a
 *   `kit::ModelDocumentPayload` (or a format's `read` returning one) gets the ordinary `model` document with the
 *   type's acceptance rule applied (`prepareModelForViewer()`).
 * - The payload states no source, so the document records none: `reload_document` refuses it and a save-as names a
 *   writable format (`N15`). A format-opened document gets its source from DocumentManager::openFormat().
 * - A null model, or a model the viewer refuses, answers nullptr (the reason is logged).
 *
 * @param payload The model and its display name; borrowed for the call.
 * @return The new document (the caller owns it), or an empty pointer.
 */
inline std::unique_ptr<vn::appfw::Document> openModelDocumentPayload(const kit::ModelDocumentPayload& payload)
{
    if (payload.model == nullptr) {
        return nullptr;
    }
    if (const auto rejection = prepareModelForViewer(*payload.model)) {
        return detail::rejectModel(vn::String(u8"the loaded model ") + *rejection);
    }
    return std::make_unique<ModelDocument>(payload.display_name, payload.model, payload.topology_map);
}

} // namespace meshstudio

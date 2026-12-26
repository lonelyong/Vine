#pragma once

#include <memory>
#include <utility>

#include <meshstudio/kit/ModelDocumentPayload.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/Model.hpp>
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
 * - The reason is a diagnostic (English, never translated): the log is where a refusal is investigated, and the
 *   command half carries the same sentence in its `Failed` result.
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
 * @brief The ONE door that turns a model plus its identity into a `ModelDocument`.
 *
 * @details
 * - Every payload opener and format door delegates here, so the viewer acceptance rule (`prepareModelForViewer()`:
 *   at least one entry draws triangles and missing normal channels are authored) is applied at the document boundary
 *   exactly once. The rule is idempotent, so a model already prepared by a read passes through unchanged.
 * - A null model or a model the viewer refuses logs its diagnostic and returns null, letting the framework try the
 *   next opener.
 *
 * @param display_name Document title.
 * @param source       Document source; invalid means the document has no origin.
 * @param model        Model to install; null is refused.
 * @param topology_map Optional topology-map sidecar paired with @p model.
 * @return The new document, or null when the model is missing or refused.
 */
inline std::unique_ptr<vn::appfw::Document> openModelDocument(vn::String display_name,
                                                              vn::appfw::DocumentSource source,
                                                              vn::sptr<vn::models::Model> model,
                                                              vn::sptr<const vn::brep::TopologyMap> topology_map = {})
{
    if (model == nullptr) {
        return nullptr;
    }
    if (const auto rejection = prepareModelForViewer(*model)) {
        return detail::rejectModel(vn::String(u8"the loaded model ") + *rejection);
    }
    return std::make_unique<ModelDocument>(std::move(display_name), std::move(source), std::move(model),
                                           std::move(topology_map));
}

/**
 * @brief Wraps one triangle mesh as the single-node, single-entry model shape every document uses.
 *
 * @details
 * - A memory-built mesh and a file-read model have the same shape once opened, so the view has one model contract
 *   (`meshstudio.md` 2.2). The wrapper copies no mesh data: the node refers to entry 0.
 *
 * @param name Display name; also the node's name.
 * @param mesh Mesh to wrap; null yields an empty handle.
 * @return The single-node model, or empty when @p mesh is null.
 */
inline vn::sptr<vn::models::Model> singleMeshModel(const vn::String& name,
                                                    vn::sptr<vn::models::TriangleMesh> mesh)
{
    if (mesh == nullptr) {
        return {};
    }
    auto                    model = vn::make_shared<vn::models::Model>();
    vn::models::Model::Node node;
    node.name   = name;
    node.meshes = { 0U };
    vn::models::Model::Entry entry;
    entry.mesh = std::move(mesh);
    model->setNodes({ std::move(node) });
    model->setMeshes({ std::move(entry) });
    model->setRoot(0U);
    return model;
}

/**
 * @brief Turns an in-memory mesh payload into a model document.
 *
 * @param payload The mesh and its display name; borrowed for the call.
 * @return The new document, or null when the payload carries no mesh.
 */
inline std::unique_ptr<vn::appfw::Document> openMeshPayload(const MeshPayload& payload)
{
    if (payload.mesh == nullptr) {
        return nullptr;
    }
    return openModelDocument(payload.name, {}, singleMeshModel(payload.name, payload.mesh), {});
}

/**
 * @brief Reads a mesh file payload into a model document (the opener reads; the payload only names the file).
 *
 * @param payload The file path to read; borrowed for the call.
 * @return The new document, or null when the file cannot be read or what it holds is refused.
 */
inline std::unique_ptr<vn::appfw::Document> openMeshFilePayload(const MeshFilePayload& payload)
{
    const ModelFileReadResult read = readModelFile(payload.file_path);
    if (read.model == nullptr) {
        return detail::rejectModel(read.reason);
    }
    return openModelDocument(read.display_name, read.source, read.model, read.topology_map);
}

/**
 * @brief Turns an already-read model payload into a document (the application-thread half of a command).
 *
 * @param payload The model, identity and optional topology map; borrowed for the call.
 * @return The new document, or null when the model is missing or refused.
 */
inline std::unique_ptr<vn::appfw::Document> openLoadedModelPayload(const LoadedModelPayload& payload)
{
    return openModelDocument(payload.display_name, payload.source, payload.model, payload.topology_map);
}

/**
 * @brief Turns the kit's content payload into a model document (the public creation entry, `meshstudio.md` 2.20).
 *
 * @details
 * - The payload states no source, so the document records none: `reload_document` refuses it and a save-as names a
 *   writable format. A format-opened document gets its source from `DocumentManager::openFormat()`.
 *
 * @param payload The model and its display name; borrowed for the call.
 * @return The new document, or null when the model is missing or refused.
 */
inline std::unique_ptr<vn::appfw::Document> openModelDocumentPayload(const kit::ModelDocumentPayload& payload)
{
    return openModelDocument(payload.display_name, {}, payload.model, payload.topology_map);
}

} // namespace meshstudio

#pragma once

#include <memory>
#include <utility>

#include <meshstudio/kit/MeshDocumentPayload.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "MeshDocument.hpp"
#include "MeshRead.hpp"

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
inline std::unique_ptr<vn::appfw::Document> rejectMeshModel(const vn::String& reason)
{
    VN_LOGW("meshstudio: {}", reason.as_std_str());
    return nullptr;
}

} // namespace detail

/**
 * @brief The ONE door that turns a model plus its display name into a `MeshDocument`.
 *
 * @details
 * - Every payload opener delegates here, so the viewer acceptance rule (`prepareModelForViewer()`: at least one entry
 *   draws triangles and missing normal channels are authored) is applied at the document boundary exactly once. The
 *   rule is idempotent, so a model already prepared by a read passes through unchanged.
 * - A null model or a model the viewer refuses logs its diagnostic and returns null, letting the framework try the
 *   next opener.
 * - The document records no source at construction: a format-open document's origin is recorded by the framework's
 *   format flow, and an in-memory payload has none.
 *
 * @param display_name Document title.
 * @param model        Model to install; null is refused.
 * @return The new document, or null when the model is missing or refused.
 */
inline std::unique_ptr<vn::appfw::Document> openMeshDocument(vn::String display_name, vn::sptr<vn::models::Model> model)
{
    if (model == nullptr) {
        return detail::rejectMeshModel(vn::String(u8"no model was provided"));
    }
    if (const auto rejection = prepareModelForViewer(*model)) {
        return detail::rejectMeshModel(vn::String(u8"the loaded model ") + *rejection);
    }
    return std::make_unique<MeshDocument>(std::move(display_name), std::move(model));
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
 * @brief Turns the kit's content payload into a mesh document (the public creation entry, `meshstudio.md` 2.20).
 *
 * @details
 * - The payload states no source, so the document records none: `reload_document` refuses it and a save-as names a
 *   writable format. A format-opened document gets its origin from `DocumentManager::openFormat()`.
 *
 * @param payload The model and its display name; borrowed for the call.
 * @return The new document, or null when the model is missing or refused.
 */
inline std::unique_ptr<vn::appfw::Document> openMeshDocumentPayload(const kit::MeshDocumentPayload& payload)
{
    return openMeshDocument(payload.display_name, payload.model);
}

} // namespace meshstudio

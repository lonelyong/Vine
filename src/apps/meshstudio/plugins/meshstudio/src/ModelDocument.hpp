#pragma once

#include <cstddef>
#include <utility>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace meshstudio
{

/**
 * @brief The triangles one mesh draws, whatever its face layout.
 *
 * @details
 * - A triangle mesh answers its own count; a quad or mixed mesh is triangulated first (the same conversion the
 *   renderer and the exporter apply), because "triangles" is the number the panel and the size readout mean.
 * - One implementation: `ModelDocument`'s totals and the structure panel's per-part row both call this, so a new
 *   face layout changes one place.
 *
 * @param mesh Mesh to count; borrowed.
 * @return The triangle count, 0 for a mesh with no face layout.
 */
inline std::size_t meshTriangleCount(const vn::models::Mesh& mesh)
{
    if (const auto* triangle = vn::obj_cast<vn::models::TriangleMesh>(&mesh)) {
        return triangle->triangleCount();
    }
    if (const auto* quad = vn::obj_cast<vn::models::QuadMesh>(&mesh)) {
        return quad->toTriangleMesh()->triangleCount();
    }
    if (const auto* mixed = vn::obj_cast<vn::models::MixedMesh>(&mesh)) {
        return mixed->toTriangleMesh()->triangleCount();
    }
    return 0;
}

/**
 * @brief The Mesh Studio document: one parsed generic model plus the identity that says where it came from.
 *
 * @details
 * - The document owns data only and never touches rendering: a view is its consumer and is created by the host
 *   after the window is ready (`appfw-document-model.md` 3.1.5). The opener turns a payload into this object.
 * - It holds `models::Model` rather than a flattened mesh because structure is part of the model (node transforms,
 *   multiple parts, per-part materials); flattening is the view's decision, not the document's. An in-memory mesh
 *   payload is wrapped as a single-node model by `singleMeshModel()`, so every payload has one shape here and
 *   `openModelDocument()` is the one document door.
 * - Its type id is `"model"` (`kTypeId`): MeshStudio has one document type for its mesh formats and in-memory
 *   payloads. B-rep files are a separate document type owned by BrepStudio.
 * - The source (`Document::source()`) is written by the opener at construction. The document stores it but does not
 *   interpret it; reload and future save follow the same source, so the document holds no second pristine copy of
 *   the model (`meshstudio-reload.md` 2.2).
 */
class ModelDocument : public vn::appfw::ContentDocument {
  public:
    /// The type id used for registration, `typeId()`, and panel recognition.
    static constexpr const char8_t* kTypeId = u8"model";

  public:
    /**
     * @brief Builds a model document around a structured model.
     *
     * @param name  Display name shown by panels and tabs.
     * @param model Parsed model; may be null (an empty document with zero counts).
     */
    ModelDocument(vn::String name, vn::sptr<vn::models::Model> model)
      : name_(std::move(name))
      , model_(std::move(model))
    {
        recount();
    }

    /**
     * @brief Builds a model document read from a source.
     *
     * @details
     * - The source is the framework value (scheme plus address); the opener knows where the content came from and
     *   writes that source, while the document only stores it. It is the single answer for reload and save; export
     *   and edits do not change it (`meshstudio-reload.md` 2.2 / C4).
     *
     * @param name   Display name (the file name for a file open).
     * @param source Content source; an invalid source means no origin.
     * @param model  Parsed model; may be null.
     */
    ModelDocument(vn::String name, vn::appfw::DocumentSource source, vn::sptr<vn::models::Model> model)
      : ModelDocument(std::move(name), std::move(model))
    {
        setSource(std::move(source));
    }

  public:
    vn::String typeId() const override
    {
        return vn::String(kTypeId);
    }

    /**
     * @brief Returns the document title.
     *
     * @return Display name.
     */
    vn::String title() const override
    {
        return name_;
    }

    /**
     * @brief A dirty document still closes: the product installs no close question and keeps no undo yet.
     *
     * @details
     * - Content can be written through the shell's save/save-as formats or kept by an explicit export, but this
     *   product has no close question yet; `meshstudio.md` `N5` and backlog `M5` add refusal and the question
     *   together.
     *
     * @return Always true.
     */
    bool canClose() const override
    {
        return true;
    }

  public:
    /**
     * @brief Returns the vertex total across all mesh entries.
     *
     * @return Vertex count; 0 for an empty document.
     */
    std::size_t vertexCount() const
    {
        return vertices_;
    }

    /**
     * @brief Returns the triangle total across all triangle-bearing entries.
     *
     * @return Triangle count; 0 for an empty document.
     */
    std::size_t triangleCount() const
    {
        return triangles_;
    }

    /**
     * @brief Returns the part count, one per mesh entry.
     *
     * @details
     * - A topology-free model counts entries: two nodes referencing one shared entry count one part. Entries with a
     *   null mesh are skipped.
     *
     * @return Part count; 0 for an empty document.
     */
    std::size_t partCount() const
    {
        return parts_;
    }

    /**
     * @brief Returns the document's model for in-place edits or replacement.
     *
     * @return Borrowed model; null when the document is empty.
     */
    vn::rptr<vn::models::Model> model()
    {
        return model_.get();
    }

    /**
     * @brief Returns the document's model for read-only inspection.
     *
     * @return Borrowed model; null when the document is empty.
     */
    vn::rptr<const vn::models::Model> model() const
    {
        return model_.get();
    }

    /**
     * @brief Returns the shared model handle used by the type's content callback.
     *
     * @return Shared model; empty when the document is empty.
     */
    vn::sptr<vn::models::Model> sharedModel() const
    {
        return model_;
    }

    /**
     * @brief Announces that the in-place model changed: recount, mark dirty and trigger `changed` once.
     *
     * @details
     * - Commands mutate the model through `model()` and call this one entry when done, so there is one broadcast
     *   shape. `ContentDocument` marks dirty and triggers `changed`; the subclass refreshes the counts first.
     */
    void commitChange() override
    {
        recount();
        vn::appfw::ContentDocument::commitChange();
    }

    /**
     * @brief Replaces the model and announce the replacement through `commitChange()`.
     *
     * @param model New model; may be null (an empty model).
     */
    void replaceModel(vn::sptr<vn::models::Model> model)
    {
        model_ = std::move(model);
        commitChange();
    }

    /**
     * @brief Installs content that equals its source: take ownership, recount, clear dirty and trigger `changed` once.
     *
     * @details
     * - Unlike `replaceModel()`, this is not an edit: the content equals the source, so the document is clean after
     *   one broadcast. View and panels observe the new content and `isDirty() == false` together.
     *
     * @param model Model read from the source; may be null.
     */
    void adoptSourceModel(vn::sptr<vn::models::Model> model)
    {
        model_ = std::move(model);
        recount();
        vn::appfw::ContentDocument::adoptContent();
    }

  private:
    /// Refreshes the cached counts after a model adoption or committed edit.
    void recount()
    {
        vertices_  = 0;
        triangles_ = 0;
        parts_     = 0;
        if (model_ == nullptr) {
            return;
        }
        for (const vn::models::Model::Entry& entry : model_->meshes()) {
            if (entry.mesh == nullptr) {
                continue;
            }
            ++parts_;
            if (const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get())) {
                vertices_ += mesh->vertexCount();
                triangles_ += meshTriangleCount(*mesh);
            }
        }
    }

  private:
    vn::String                  name_;
    vn::sptr<vn::models::Model> model_;
    std::size_t                 vertices_{ 0 };
    std::size_t                 triangles_{ 0 };
    std::size_t                 parts_{ 0 };
};

} // namespace meshstudio

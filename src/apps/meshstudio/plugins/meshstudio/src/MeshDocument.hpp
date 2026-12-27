#pragma once

#include <cstddef>
#include <utility>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/models/Model.hpp>

namespace meshstudio
{

/**
 * @brief The MeshStudio document: one parsed generic model plus the identity that says where it came from.
 *
 * @details
 * - The document owns content only and never touches rendering: a view is its consumer and is created by the host
 *   after the window is ready (`appfw-document-model.md` 3.1.5). The opener turns a payload into this object.
 * - It holds `models::Model` rather than a flattened mesh because structure is part of the model (node transforms,
 *   multiple nodes, entries pairing a mesh with its material); flattening is the view's decision, not the document's.
 *   The vocabulary is the model's own: a **node** is one structural part/placement, an **entry** is one mesh plus its
 *   material, and a **triangle** is an entry-local ordinal. No "part" alias is used for either.
 * - Its type id is `"mesh"` (`kTypeId`): MeshStudio owns the mesh document type and its meshio formats. B-rep files
 *   are a separate document type owned by BrepStudio.
 * - The source (`Document::source()`) is recorded by the framework when a format opens the document; the document
 *   stores it but does not interpret it. Reload and save follow the same source, so the document holds no second
 *   pristine copy of the model (`meshstudio-reload.md` 2.2).
 */
class MeshDocument : public vn::appfw::ContentDocument {
  public:
    /// The type id used for registration, `typeId()`, and panel recognition.
    static constexpr const char8_t* kTypeId = u8"mesh";

  public:
    /**
     * @brief Builds a mesh document around a structured model.
     *
     * @param name  Display name shown by panels and tabs.
     * @param model Parsed model; may be null (an empty document with zero counts).
     */
    MeshDocument(vn::String name, vn::sptr<vn::models::Model> model)
      : name_(std::move(name))
      , model_(std::move(model))
    {
        recount();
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
     * @details
     * - Counts each entry once, whether or not several nodes reference it; this is the model's stored channel total.
     *
     * @return Vertex count; 0 for an empty document.
     */
    std::size_t vertexCount() const
    {
        return vertices_;
    }

    /**
     * @brief Returns the triangle total across all mesh entries.
     *
     * @details
     * - Counts each entry once, whether or not several nodes reference it; quad and mixed meshes answer through the
     *   one `Mesh::triangleCount()` rule.
     *
     * @return Triangle count; 0 for an empty document.
     */
    std::size_t triangleCount() const
    {
        return triangles_;
    }

    /**
     * @brief Returns the mesh-entry count, one per non-null entry.
     *
     * @details
     * - An entry is a mesh plus its material, not a structural part: two nodes referencing one shared entry count
     *   one mesh. Entries with a null mesh are skipped.
     *
     * @return Mesh count; 0 for an empty document.
     */
    std::size_t meshCount() const
    {
        return meshes_;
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
     * @brief Replaces the model and announces the replacement through `commitChange()`.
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
        meshes_    = 0;
        if (model_ == nullptr) {
            return;
        }
        for (const vn::models::Model::Entry& entry : model_->meshes()) {
            if (entry.mesh == nullptr) {
                continue;
            }
            ++meshes_;
            if (const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get())) {
                vertices_ += mesh->vertexCount();
                triangles_ += mesh->triangleCount();
            }
        }
    }

  private:
    vn::String                  name_;
    vn::sptr<vn::models::Model> model_;
    std::size_t                 vertices_{ 0 };
    std::size_t                 triangles_{ 0 };
    std::size_t                 meshes_{ 0 };
};

} // namespace meshstudio

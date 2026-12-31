#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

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
 *   multiple nodes, entries pairing a mesh with their material); flattening is the view's decision, not the document's.
 *   The vocabulary is the model's own: a **node** is one structural part/placement, an **entry** is one mesh plus its
 *   material, and a **triangle** is an entry-local ordinal. No "part" alias is used for either.
 * - Its type id is `"mesh"` (`kTypeId`): MeshStudio owns the mesh document type and its meshio formats. B-rep files
 *   are a separate document type owned by BrepStudio.
 * - The source (`Document::source()`) is recorded by the framework when a format opens the document; the document
 *   stores it but does not interpret it. Reload and save follow the same source, so the document holds no second
 *   pristine copy of the model (`meshstudio-reload.md` 2.2).
 * - Edits run on an isolated working copy obtained from `beginEdit()`, and are installed through `commitEdit()`
 *   against the revision the copy was taken from. A stale or cancelled edit leaves the document, history and dirty
 *   state untouched; the document commits accepted edits through its own history and broadcast.
 * - Undo/redo is a bounded stack of shallow model snapshots (nodes and entries copied, meshes and materials shared).
 *   The history relies on the operation rule that an edit replaces entries instead of mutating a mesh object a
 *   snapshot may share; dirty is derived from whether the current content equals the saved baseline.
 */
class MeshDocument : public vn::appfw::ContentDocument {
  public:
    /// The type id used for registration, `typeId()`, and panel recognition.
    static constexpr const char8_t* kTypeId = u8"mesh";

    /// Maximum number of undo snapshots retained; the oldest is dropped when the stack is full.
    static constexpr std::size_t kMaxHistoryDepth = 64u;

    /**
     * @brief An isolated working copy and the document revision it was taken from.
     *
     * @details
     * - `model` is a structure copy sharing mesh and material objects with the document's content. An operation runs
     *   on it without touching the document; `commitEdit()` accepts the result only for the document that issued the
     *   request, while its revision is still `revision`, and while the working copy exists.
     */
    struct EditRequest {
        vn::sptr<vn::models::Model> model;    ///< Working copy; null for an empty document.
        std::uint64_t               revision{ 0 }; ///< Document revision the working copy was taken from.
        const MeshDocument*         owner{ nullptr }; ///< Document that issued the request; borrowed.
    };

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
        current_snapshot_ = snapshotOf(model_);
        baseline_         = current_snapshot_;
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
     * @brief Returns the document's model for inspection or a direct, replace-only edit.
     *
     * @warning
     * - An edit that mutates a mesh object in place breaks the shallow undo snapshots that may share it. Editing
     *   commands use `beginEdit()`/`commitEdit()` and replace entries instead.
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
     * @brief Returns the content revision, which advances on every accepted edit, undo, redo or adoption.
     *
     * @details
     * - `EditRequest::revision` is compared against this value before a working-copy result is installed, so an edit
     *   computed against a superseded content state is refused instead of overwriting newer work.
     *
     * @return Monotonic content revision (starts at 0).
     */
    std::uint64_t revision() const noexcept
    {
        return revision_;
    }

    /**
     * @brief Takes an isolated working copy of the current model for an edit.
     *
     * @details
     * - The copy shares meshes and materials with the document (O(#nodes + #entries)); operations replace entries
     *   instead of writing through a shared mesh, so the copy can be prepared on any thread without touching the
     *   document. Install the result through `commitEdit()`.
     *
     * @return The working copy and the revision it was taken from; `model` is null for an empty document.
     */
    EditRequest beginEdit() const
    {
        EditRequest request;
        request.revision = revision_;
        request.owner    = this;
        if (model_ != nullptr) {
            request.model = copyStructure(*model_);
        }
        return request;
    }

    /**
     * @brief Installs the result of a working-copy edit when the document still owns the request and its revision.
     *
     * @details
     * - Refuses a request issued by another document, an empty document request, a null edited model, or a stale
     *   request (another edit, undo, redo or reload moved the revision on) and leaves the document, history and dirty
     *   state untouched.
     * - On success installs @p edited, pushes the prior snapshot on the undo stack, clears redo, advances the
     *   revision, recounts, derives dirty from the saved baseline and triggers `changed` exactly once.
     *
     * @param request The edit request the working copy was taken from; borrowed.
     * @param edited  The edited model to install (normally `request.model` after the operation).
     * @return true when the edit was installed; false when the request is refused or stale.
     */
    bool commitEdit(const EditRequest& request, vn::sptr<vn::models::Model> edited)
    {
        if (request.owner != this || request.model == nullptr || edited == nullptr || request.revision != revision_) {
            return false;
        }
        model_ = std::move(edited);
        commitChange();
        return true;
    }

    /**
     * @brief Announces that the model changed: push the prior snapshot, recount, update dirty and trigger `changed`.
     *
     * @details
     * - The prior committed snapshot moves to the undo stack, the redo stack is cleared, the content revision
     *   advances and the new snapshot is compared with the saved baseline to derive dirty. One call triggers
     *   `changed` exactly once.
     * - Commands normally reach this through `commitEdit()`; a direct caller of `commitChange()` is responsible
     *   for having replaced entries rather than mutating a shared mesh in place.
     */
    void commitChange() override
    {
        ++revision_;
        recount();
        undo_stack_.push_back(std::move(current_snapshot_));
        trimHistory();
        redo_stack_.clear();
        current_snapshot_ = snapshotOf(model_);
        announceContentState();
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
     * - The history is cleared and the installed content becomes the new baseline: a reload is a new starting point,
     *   not an undoable step.
     *
     * @param model Model read from the source; may be null.
     */
    void adoptSourceModel(vn::sptr<vn::models::Model> model)
    {
        model_ = std::move(model);
        ++revision_;
        recount();
        undo_stack_.clear();
        redo_stack_.clear();
        current_snapshot_ = snapshotOf(model_);
        baseline_         = current_snapshot_;
        vn::appfw::ContentDocument::adoptContent();
    }

    /// @return Whether there is a prior snapshot to restore.
    bool canUndo() const noexcept
    {
        return !undo_stack_.empty();
    }

    /// @return Whether there is an undone snapshot to reapply.
    bool canRedo() const noexcept
    {
        return !redo_stack_.empty();
    }

    /// @return Number of undo snapshots currently kept.
    std::size_t undoDepth() const noexcept
    {
        return undo_stack_.size();
    }

    /// @return Number of redo snapshots currently kept.
    std::size_t redoDepth() const noexcept
    {
        return redo_stack_.size();
    }

    /**
     * @brief Restores the previous snapshot, pushing the current one on the redo stack.
     *
     * @details
     * - Advances the revision, recounts, announces `changed` once and derives dirty from the saved baseline: undoing
     *   back to the saved content clears dirty.
     *
     * @return true when a snapshot was restored; false when the undo stack is empty.
     */
    bool undo()
    {
        return restoreSnapshot(undo_stack_, redo_stack_);
    }

    /**
     * @brief Reapplies the snapshot most recently undone.
     *
     * @return true when a snapshot was restored; false when the redo stack is empty.
     */
    bool redo()
    {
        return restoreSnapshot(redo_stack_, undo_stack_);
    }

  protected:
    /**
     * @brief Records the current content as the saved baseline without announcing a change.
     *
     * @details
     * - The manager calls this after a successful write; an undo away from the saved content is dirty again and
     *   redo back to it is clean.
     */
    void markSaved() override
    {
        baseline_ = snapshotOf(model_);
        vn::appfw::ContentDocument::markSaved();
    }

  private:
    /**
     * @brief Copies a model's structure (root, nodes, entries) while sharing meshes and materials.
     *
     * @details
     * - This is the shallow snapshot working copies and history use: O(#nodes + #entries), and valid because every
     *   edit replaces entries/nodes rather than mutating a mesh an older snapshot shares.
     *
     * @param source Model to copy; borrowed.
     * @return A fresh model object with the same structure and shared content.
     */
    static vn::sptr<vn::models::Model> copyStructure(const vn::models::Model& source)
    {
        auto copy = vn::make_shared<vn::models::Model>();
        copy->setRoot(source.root());
        copy->setNodes(source.nodes());
        copy->setMeshes(source.meshes());
        return copy;
    }

    /// @return A fresh structure snapshot of @p model, or null when the document is empty.
    static vn::sptr<vn::models::Model> snapshotOf(const vn::sptr<vn::models::Model>& model)
    {
        return model != nullptr ? copyStructure(*model) : nullptr;
    }

    /**
     * @brief Moves the current snapshot onto @p target and restores the newest snapshot from @p source.
     *
     * @param source Stack holding the snapshot to restore; must be non-empty for a move to happen.
     * @param target Stack receiving the current snapshot (undo's redo stack, or redo's undo stack).
     * @return true when a snapshot was restored.
     */
    bool restoreSnapshot(std::vector<vn::sptr<vn::models::Model>>& source,
                         std::vector<vn::sptr<vn::models::Model>>& target)
    {
        if (source.empty()) {
            return false;
        }
        ++revision_;
        target.push_back(std::move(current_snapshot_));
        model_ = std::move(source.back());
        source.pop_back();
        trimHistory();
        recount();
        current_snapshot_ = snapshotOf(model_);
        announceContentState();
        return true;
    }

    /// Drops the oldest snapshots beyond kMaxHistoryDepth.
    void trimHistory()
    {
        if (undo_stack_.size() > kMaxHistoryDepth) {
            undo_stack_.erase(undo_stack_.begin(),
                              undo_stack_.begin() + static_cast<std::ptrdiff_t>(undo_stack_.size() - kMaxHistoryDepth));
        }
    }

    /// @return True when two model structures state the same nodes, entries and content identities.
    static bool sameStructure(const vn::models::Model& left, const vn::models::Model& right)
    {
        if (left.root() != right.root() || left.nodes().size() != right.nodes().size() ||
            left.meshes().size() != right.meshes().size()) {
            return false;
        }
        for (std::size_t node = 0; node < left.nodes().size(); ++node) {
            const vn::models::Model::Node& a = left.nodes()[node];
            const vn::models::Model::Node& b = right.nodes()[node];
            if (a.name != b.name || !(a.transform == b.transform) || a.children != b.children || a.meshes != b.meshes) {
                return false;
            }
        }
        for (std::size_t entry = 0; entry < left.meshes().size(); ++entry) {
            if (left.meshes()[entry].mesh.get() != right.meshes()[entry].mesh.get() ||
                left.meshes()[entry].material.get() != right.meshes()[entry].material.get()) {
                return false;
            }
        }
        return true;
    }

    /// @return True when the current model equals the saved baseline.
    bool matchesBaseline() const noexcept
    {
        if (model_ == nullptr || baseline_ == nullptr) {
            return model_ == nullptr && baseline_ == nullptr;
        }
        return sameStructure(*model_, *baseline_);
    }

    /// Triggers one content announcement and sets dirty from the saved baseline.
    void announceContentState()
    {
        if (matchesBaseline()) {
            vn::appfw::ContentDocument::adoptContent();
        }
        else {
            vn::appfw::ContentDocument::commitChange();
        }
    }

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
    std::uint64_t               revision_{ 0 };
    /// Snapshot of the last committed content, used to build the next undo entry.
    vn::sptr<vn::models::Model> current_snapshot_;
    /// Snapshot of the content a save would write; dirty means the current content differs from it.
    vn::sptr<vn::models::Model> baseline_;
    /// Bounded stack of prior snapshots, oldest first.
    std::vector<vn::sptr<vn::models::Model>> undo_stack_;
    /// Stack of undone snapshots, most recently undone last.
    std::vector<vn::sptr<vn::models::Model>> redo_stack_;
};

} // namespace meshstudio

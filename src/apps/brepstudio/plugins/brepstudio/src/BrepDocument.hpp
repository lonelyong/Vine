#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <brepstudio/kit/Editing.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/Model.hpp>

#include "BrepDisplayOptions.hpp"

namespace brepstudio
{

/**
 * @brief The `brep` document: one immutable assembly source, its paired display projection and the edit history.
 *
 * @details
 * - The document owns the source snapshot and the derived `TessellatedAssembly` as one revision; the source is the
 *   truth for editing and the generic model is what the view draws. Every installation validates the pair
 *   (`AssemblyTopology::matchesModel()`) before replacing either half, so a mismatched projection is refused rather
 *   than installed and later misaddressed.
 * - An edit runs the kit operation first, then installs the new source and projection together under one revision,
 *   records the previous snapshot in the document-owned undo stack and announces one change. A refusal mutates
 *   nothing: revision, dirty flag, history and both halves stay as they were.
 * - Undo/redo restore an exact prior source+projection snapshot. The initial open/reload snapshot is the clean
 *   baseline: undoing back to it clears the dirty flag; an edit or redo away from it marks the document dirty.
 * - The transaction's element transition (`lastElementTransition()`) describes how the current revision's edited
 *   body related to the previous one so the view can remap selection through `ElementMap` instead of guessing
 *   ordinals. It is cleared by undo/redo/reload where no linear edit map applies; selection reconciliation then
 *   keeps only ids present in the restored source.
 * - The document owns a derived `TessellationCache` for edit re-projections: unchanged body revisions reuse their
 *   tessellated entries and maps, while an edited body misses because its revision object is new. Selection and
 *   visibility stay in the view; the document holds neither.
 */
class BrepDocument : public vn::appfw::ContentDocument {
  public:
    /// Registered document type id.
    static constexpr const char8_t* kTypeId = u8"brep";

    /**
     * @brief The explicit element transition of the most recent linear edit.
     *
     * @details
     * - `part`/`body` are the stable ids of the edited definition/body and `elements` maps old to new `ElementId`s.
     *   Only a successful edit sets it; undo, redo and reload clear it because those transitions are not represented
     *   by that map.
     */
    struct ElementTransition {
        vn::brep::PartId    part;      ///< Stable edited part definition id in the current revision.
        vn::brep::BodyId    body;      ///< Stable edited body definition id inside that part.
        vn::brep::ElementMap elements; ///< Old-to-new element id map of the edit.
    };

  public:
    /**
     * @brief Builds a document from an immutable source snapshot and its display projection.
     *
     * @param name     Display name (file name when opened from a file).
     * @param source   Source location; empty for a memory payload.
     * @param assembly Source assembly snapshot; null means an empty document.
     * @param display  Display projection paired with @p assembly; null means no projection.
     * @param options  Projection options used for edit re-tessellation.
     */
    BrepDocument(vn::String name, vn::appfw::DocumentSource source,
                 vn::sptr<const vn::brep::Assembly> assembly,
                 vn::sptr<const vn::brep::TessellatedAssembly> display,
                 vn::brep::TessellationOptions options = brepDisplayOptions())
      : name_(std::move(name))
      , tessellation_options_(std::move(options))
    {
        setSource(std::move(source));
        if (!isValidPair(assembly, display)) {
            if (display != nullptr) {
                VN_LOGW("brepstudio: discarded a display projection that does not fit its source model");
            }
            display_.reset();
        }
        assembly_ = std::move(assembly);
        display_  = std::move(display);
        recount();
        baseline_ = currentSnapshot();
    }

    /**
     * @brief Convenience constructor for a document with no source (a memory payload).
     *
     * @param name     Display name.
     * @param assembly Source assembly snapshot.
     * @param display  Display projection.
     * @param options  Projection options used for edit re-tessellation.
     */
    BrepDocument(vn::String name, vn::sptr<const vn::brep::Assembly> assembly,
                 vn::sptr<const vn::brep::TessellatedAssembly> display,
                 vn::brep::TessellationOptions options = brepDisplayOptions())
      : BrepDocument(std::move(name), {}, std::move(assembly), std::move(display), std::move(options))
    {}

    vn::String typeId() const override
    {
        return vn::String(kTypeId);
    }

    vn::String title() const override
    {
        return name_;
    }

    bool canClose() const override
    {
        // The product has no save format or close question yet: edits are in-memory and undoable, and refusing close
        // without a question seam would trap the user. Revisit when the STEP writer/close question lands (BS1).
        return true;
    }

  public:
    /**
     * @brief Returns the immutable source assembly.
     *
     * @return Borrowed source snapshot, or null when empty.
     */
    vn::rptr<const vn::brep::Assembly> assembly() const noexcept
    {
        return assembly_.get();
    }

    /**
     * @brief Returns the shared source handle (for payload/content callbacks).
     *
     * @return Owning shared handle; may be null.
     */
    const vn::sptr<const vn::brep::Assembly>& sharedAssembly() const noexcept
    {
        return assembly_;
    }

    /**
     * @brief Returns the derived display projection.
     *
     * @return Borrowed projection, or null when the document is empty/invalid.
     */
    vn::rptr<const vn::brep::TessellatedAssembly> display() const noexcept
    {
        return display_.get();
    }

    /**
     * @brief Returns the shared display projection handle.
     *
     * @return Owning shared handle; may be null.
     */
    const vn::sptr<const vn::brep::TessellatedAssembly>& sharedDisplay() const noexcept
    {
        return display_;
    }

    /**
     * @brief Returns the generic display model.
     *
     * @return Borrowed model, or null when there is no projection.
     */
    vn::rptr<const vn::models::Model> model() const noexcept
    {
        return display_ != nullptr ? display_->model.get() : nullptr;
    }

    /**
     * @brief Returns the projection options used for edit re-tessellation.
     *
     * @return Borrowed options value.
     */
    const vn::brep::TessellationOptions& tessellationOptions() const noexcept
    {
        return tessellation_options_;
    }

    /// @return Number of expanded part-instance occurrences across the source definition graph.
    std::size_t partCount() const noexcept
    {
        return parts_;
    }

    /// @return Number of non-null bodies across all part definitions.
    std::size_t bodyCount() const noexcept
    {
        return bodies_;
    }

    /// @return Total face count across body topology tables (shared definitions counted once).
    std::size_t faceCount() const noexcept
    {
        return faces_;
    }

    /// @return Total edge count across body topology tables (shared definitions counted once).
    std::size_t edgeCount() const noexcept
    {
        return edges_;
    }

    /// @return Total triangle count over triangle mesh entries of the display model (shared entries once).
    std::size_t triangleCount() const noexcept
    {
        return triangles_;
    }

    /// @return Monotonic content revision (advances on every edit, undo, redo or reload).
    std::uint64_t revision() const noexcept
    {
        return revision_;
    }

    /**
     * @brief Returns the element transition of the most recent linear edit.
     *
     * @return The transition, or no value after construction, undo, redo, reload or a refused edit.
     */
    const std::optional<ElementTransition>& lastElementTransition() const noexcept
    {
        return last_transition_;
    }

    /// @return Whether there is a prior source snapshot to restore.
    bool canUndo() const noexcept
    {
        return !undo_stack_.empty();
    }

    /// @return Whether there is an undone source snapshot to reapply.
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
     * @brief Deletes faces from one body definition and atomically installs the edited source + projection.
     *
     * @details
     * - Calls `brepstudio::Kit`'s assembly edit operation on the current source snapshot with this document's
     *   projection cache. A refusal returns the edit result unchanged and leaves the document source, projection,
     *   revision, dirty flag and history untouched.
     * - On success the new source and paired projection are installed under one revision, the previous snapshot is
     *   pushed on the undo stack, the redo stack is cleared, the element transition is recorded and one `changed`
     *   signal is fired. Editing a shared part definition affects every occurrence path reaching it.
     *
     * @param part     Stable part definition id to edit.
     * @param body     Stable body definition id inside that definition.
     * @param face_ids Face element ids to delete.
     * @return The kit edit result, including `elements` on success or `reason` on refusal.
     */
    kit::AssemblyEditResult deleteFaces(const vn::brep::PartId part, const vn::brep::BodyId body,
                                            const std::span<const vn::brep::ElementId> face_ids)
    {
        if (assembly_ == nullptr) {
            kit::AssemblyEditResult refusal;
            refusal.part   = part;
            refusal.body   = body;
            refusal.reason = vn::String::fromUtf8("the document has no B-rep source");
            return refusal;
        }

        kit::AssemblyEditResult result =
          kit::deleteFacesInAssembly(*assembly_, part, body, face_ids, tessellation_options_, &tessellation_cache_);
        if (!result.ok || !result.changed) {
            return result;
        }
        if (!isValidPair(result.assembly, result.display)) {
            result.ok       = false;
            result.changed  = false;
            result.reason   = vn::String::fromUtf8("the edited source and display projection do not form a valid pair");
            result.assembly.reset();
            result.display.reset();
            return result;
        }

        undo_stack_.push_back(currentSnapshot());
        redo_stack_.clear();
        installSnapshot(result.assembly, result.display);
        last_transition_ = ElementTransition{ part, body, result.elements };
        ++revision_;
        commitChange();
        return result;
    }

    /**
     * @brief Restores the previous source + projection snapshot.
     *
     * @details
     * - Pushes the current snapshot on the redo stack, installs the prior one, clears the linear element transition,
     *   advances the revision and announces one change. Restoring the clean baseline clears dirty; restoring another
     *   edit snapshot leaves/marks the document dirty.
     *
     * @return true when a snapshot was restored; false when the undo stack is empty.
     */
    bool undo()
    {
        if (undo_stack_.empty()) {
            return false;
        }
        redo_stack_.push_back(currentSnapshot());
        Snapshot restored = std::move(undo_stack_.back());
        undo_stack_.pop_back();
        installSnapshot(restored.assembly, restored.display);
        last_transition_.reset();
        ++revision_;
        if (isBaseline(restored)) {
            adoptContent();
        }
        else {
            commitChange();
        }
        return true;
    }

    /**
     * @brief Reapplies the snapshot most recently undone.
     *
     * @return true when a snapshot was restored; false when the redo stack is empty.
     */
    bool redo()
    {
        if (redo_stack_.empty()) {
            return false;
        }
        undo_stack_.push_back(currentSnapshot());
        Snapshot restored = std::move(redo_stack_.back());
        redo_stack_.pop_back();
        installSnapshot(restored.assembly, restored.display);
        last_transition_.reset();
        ++revision_;
        if (isBaseline(restored)) {
            adoptContent();
        }
        else {
            commitChange();
        }
        return true;
    }

    /**
     * @brief Installs content that now equals its recorded source (reload / first adoption).
     *
     * @details
     * - Validates the pair first; an invalid or incomplete pair is refused and the document stays exactly as it was.
     * - On success replaces source and projection, makes that snapshot the new clean baseline, clears undo/redo and
     *   the linear element transition, advances the revision and announces one change through `adoptContent()`.
     *
     * @param assembly New immutable source snapshot.
     * @param display  Paired display projection.
     * @return true when the content was installed; false when the pair was refused.
     */
    bool adoptSource(vn::sptr<const vn::brep::Assembly> assembly,
                     vn::sptr<const vn::brep::TessellatedAssembly> display)
    {
        if (!isValidPair(assembly, display)) {
            return false;
        }
        installSnapshot(assembly, display);
        baseline_ = currentSnapshot();
        undo_stack_.clear();
        redo_stack_.clear();
        last_transition_.reset();
        ++revision_;
        adoptContent();
        return true;
    }

  private:
    /// One paired source + display snapshot used for the baseline and history stacks.
    struct Snapshot {
        vn::sptr<const vn::brep::Assembly>        assembly;
        vn::sptr<const vn::brep::TessellatedAssembly> display;
    };

    static bool isValidPair(const vn::sptr<const vn::brep::Assembly>& assembly,
                            const vn::sptr<const vn::brep::TessellatedAssembly>& display)
    {
        return assembly != nullptr && display != nullptr && display->model != nullptr && display->topology != nullptr &&
               display->topology->matchesModel(*display->model);
    }

    Snapshot currentSnapshot() const
    {
        return Snapshot{ assembly_, display_ };
    }

    bool isBaseline(const Snapshot& snapshot) const noexcept
    {
        return snapshot.assembly.get() == baseline_.assembly.get() && snapshot.display.get() == baseline_.display.get();
    }

    void installSnapshot(vn::sptr<const vn::brep::Assembly> assembly,
                         vn::sptr<const vn::brep::TessellatedAssembly> display)
    {
        assembly_ = std::move(assembly);
        display_  = std::move(display);
        recount();
    }

    /// Recomputes the counts shown by the info panel after an installation.
    void recount()
    {
        parts_     = 0u;
        bodies_    = 0u;
        faces_     = 0u;
        edges_     = 0u;
        triangles_ = 0u;
        if (assembly_ != nullptr) {
            std::unordered_map<std::uint64_t, std::size_t> definition_occurrences;
            const auto count_definition = [&](auto&& self, vn::brep::AssemblyId id) -> std::size_t {
                if (!id.isValid()) {
                    return 0u;
                }
                if (const auto found = definition_occurrences.find(id.value()); found != definition_occurrences.end()) {
                    return found->second;
                }
                const vn::rptr<const vn::brep::AssemblyDefinition> definition = assembly_->definition(id);
                if (definition == nullptr) {
                    return 0u;
                }
                std::size_t total = 0u;
                for (const vn::brep::Occurrence& occurrence : definition->occurrences()) {
                    if (occurrence.placesPart()) {
                        ++total;
                    }
                    else if (occurrence.placesAssembly()) {
                        total += self(self, *occurrence.assembly());
                    }
                }
                definition_occurrences.emplace(id.value(), total);
                return total;
            };
            parts_ = count_definition(count_definition, assembly_->root());
            for (const vn::sptr<const vn::brep::Part>& part : assembly_->parts()) {
                if (part == nullptr) {
                    continue;
                }
                for (const vn::sptr<const vn::brep::Body>& body : part->bodies()) {
                    if (body == nullptr) {
                        continue;
                    }
                    ++bodies_;
                    faces_ += body->topology().elementCount(vn::brep::ElementKind::Face);
                    edges_ += body->topology().elementCount(vn::brep::ElementKind::Edge);
                }
            }
        }
        if (display_ != nullptr && display_->model != nullptr) {
            for (const vn::models::Model::Entry& entry : display_->model->meshes()) {
                if (entry.mesh != nullptr) {
                    triangles_ += entry.mesh->triangleCount();
                }
            }
        }
    }

  private:
    vn::String                                     name_;
    vn::brep::TessellationOptions                  tessellation_options_;
    vn::brep::TessellationCache                    tessellation_cache_;
    vn::sptr<const vn::brep::Assembly>         assembly_;
    vn::sptr<const vn::brep::TessellatedAssembly>  display_;
    Snapshot                                       baseline_;
    std::vector<Snapshot>                          undo_stack_;
    std::vector<Snapshot>                          redo_stack_;
    std::optional<ElementTransition>               last_transition_;
    std::size_t                                    parts_{ 0 };
    std::size_t                                    bodies_{ 0 };
    std::size_t                                    faces_{ 0 };
    std::size_t                                    edges_{ 0 };
    std::size_t                                    triangles_{ 0 };
    std::uint64_t                                  revision_{ 0 };
};

} // namespace brepstudio

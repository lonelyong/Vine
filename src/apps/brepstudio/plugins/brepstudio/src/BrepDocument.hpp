#pragma once

#include <algorithm>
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
 *   truth for editing and the generic model is what the view draws. A document is either empty or holds one paired
 *   revision (`display->matches(*assembly)`), so no API observes a half-paired document. Every installation validates
 *   the pair before replacing either half, so a mismatched projection is refused rather than installed and later
 *   misaddressed.
 * - An edit runs the kit operation first, then installs the new source and projection together under one revision,
 *   records the previous snapshot in the document-owned undo stack and announces one change. A refusal mutates
 *   nothing: revision, dirty flag, history and both halves stay as they were.
 * - Undo/redo restore an exact prior source+projection snapshot. The initial open/reload snapshot is the clean
 *   baseline: undoing back to it clears the dirty flag; an edit or redo away from it marks the document dirty.
 * - The transaction's element transition (`lastElementTransition()`) describes how the current revision's edited
 *   body related to the previous one so the view can remap selection through `ElementMap` instead of guessing
 *   ordinals. It is cleared by undo/redo/reload where no linear edit map applies; selection reconciliation then
 *   keeps only ids present in the restored source.
 * - The document owns a derived `TessellationCache` for edit re-projections: its capacity is sized to the installed
 *   assembly's distinct body count within the internal record budget, and unchanged body revisions reuse their
 *   tessellated entries and maps while an edited body misses because its revision changed. The cache is seeded from
 *   the installed projection at construction and reload adoption through `TessellationCache::retain()`, so the first
 *   edit after an open hits unchanged bodies. Selection and visibility stay in the view; the document holds neither.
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

    /**
     * @brief Immutable base captured on the application thread for one worker edit.
     *
     * @details
     * - `assembly` and `options` are values; `cache` points at the document-owned derived cache, which is internally
     *   synchronized and outlives the command while the document target lives. `revision` is the document revision
     *   the request was taken from; `commitEdit()` refuses a result when the document moved on.
     */
    struct EditRequest {
        vn::sptr<const vn::brep::Assembly> assembly;    ///< Source snapshot the edit is computed against.
        vn::brep::TessellationOptions       options;    ///< Projection options for the edited snapshot.
        vn::brep::TessellationCache*        cache{ nullptr }; ///< Synchronized derived cache borrowed by the worker.
        std::uint64_t                       revision{ 0 };   ///< Document revision the request was captured at.
    };

  public:
    /**
     * @brief Builds a document from an immutable source snapshot and its display projection.
     *
     * @param name     Display name (file name when opened from a file).
     * @param source   Source location; empty for a memory payload.
     * @param assembly Source assembly snapshot; both halves must be non-null and paired for a content document.
     * @param display  Display projection paired with @p assembly; a missing or mismatched pair yields an empty
     *                 document with both halves discarded.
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
            if (assembly != nullptr || display != nullptr) {
                VN_LOGW("brepstudio: discarded a source/projection pair that does not describe one revision");
            }
            assembly.reset();
            display.reset();
        }
        installSnapshot(std::move(assembly), std::move(display));
        retainProjection();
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

    /// @return Number of placed part occurrences in the expanded product (shared definitions counted per placement).
    std::size_t partCount() const noexcept
    {
        return parts_;
    }

    /// @return Number of bodies across all placed part occurrences (shared definitions counted per placement).
    std::size_t bodyCount() const noexcept
    {
        return bodies_;
    }

    /// @return Total face count across placed body topology tables (shared definitions counted per placement).
    std::size_t faceCount() const noexcept
    {
        return faces_;
    }

    /// @return Total edge count across placed body topology tables (shared definitions counted per placement).
    std::size_t edgeCount() const noexcept
    {
        return edges_;
    }

    /// @return Total placed triangles in the display projection (a shared entry counts once per placement).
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
     * @brief Captures the immutable base and revision for a worker edit.
     *
     * @details
     * - Called on the application thread by a `LongRunning` edit command before it hops to a worker. The request
     *   shares the source snapshot and borrows the synchronized derived cache; a worker must only call the kit
     *   operation over this request and must not touch the document itself.
     *
     * @return The immutable edit request; `assembly` is null for an empty document.
     */
    EditRequest editRequest()
    {
        EditRequest request;
        request.assembly = assembly_;
        request.options  = tessellation_options_;
        request.cache    = &tessellation_cache_;
        request.revision = revision_;
        return request;
    }

    /**
     * @brief Installs a worker-computed edit result on the application thread.
     *
     * @details
     * - Refuses when the request's source/revision no longer matches the document (a newer edit, undo, redo or reload
     *   won), or when the result is not a valid paired source/projection; such a refusal leaves document, history,
     *   dirty state and view untouched. A non-success or no-op result is returned unchanged.
     * - On success pushes the prior snapshot on undo, clears redo, installs both halves under one revision, records
     *   the element transition, advances the revision and fires one `changed`.
     *
     * @param request Request the edit was computed from; borrowed.
     * @param result  Worker result; moved into the returned value.
     * @return The committed result, or a refusal with a reason and null handles.
     */
    kit::AssemblyEditResult commitEdit(const EditRequest& request, kit::AssemblyEditResult result)
    {
        if (assembly_ == nullptr || request.assembly == nullptr) {
            result.ok       = false;
            result.changed  = false;
            result.reason   = vn::String::fromUtf8("the document has no B-rep source");
            result.assembly.reset();
            result.display.reset();
            return result;
        }
        if (request.revision != revision_ || request.assembly.get() != assembly_.get()) {
            result.ok       = false;
            result.changed  = false;
            result.reason   = vn::String::fromUtf8("the document changed while the edit was running");
            result.assembly.reset();
            result.display.reset();
            return result;
        }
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
        last_transition_ = ElementTransition{ result.part, result.body, result.elements };
        ++revision_;
        commitChange();
        return result;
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
     * - This is the inline convenience for direct callers and tests; a `LongRunning` command takes `editRequest()`,
     *   computes `deleteFacesInAssembly()` on a worker and installs through `commitEdit()`.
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
            return noSourceRefusal(part, body);
        }
        const EditRequest request = editRequest();
        kit::AssemblyEditResult result =
          kit::deleteFacesInAssembly(*assembly_, part, body, face_ids, tessellation_options_, &tessellation_cache_);
        return commitEdit(request, std::move(result));
    }

    /**
     * @brief Offsets one planar face of a body definition and atomically installs the edited source + projection.
     *
     * @details
     * - Calls `offsetFaceInAssembly()` on the current snapshot with this document's projection cache and installs the
     *   result through the same revision, undo, transition and `changed` path as `deleteFaces()`. A refusal leaves
     *   document source, projection, revision, dirty flag and history untouched. This is the inline convenience; a
     *   `LongRunning` command uses `editRequest()`/`commitEdit()` with `offsetFaceInAssembly()` on a worker.
     *
     * @param part     Stable part definition id to edit.
     * @param body     Stable body definition id inside that definition.
     * @param face_id  Stable planar face element id to move.
     * @param distance Signed distance along the face's outward normal; finite.
     * @return The kit edit result, including `elements` on success or `reason` on refusal.
     */
    kit::AssemblyEditResult offsetFace(const vn::brep::PartId part, const vn::brep::BodyId body,
                                       const vn::brep::ElementId face_id, const double distance)
    {
        if (assembly_ == nullptr) {
            return noSourceRefusal(part, body);
        }
        const EditRequest request = editRequest();
        kit::AssemblyEditResult result = kit::offsetFaceInAssembly(
          *assembly_, part, body, face_id, distance, tessellation_options_, &tessellation_cache_);
        return commitEdit(request, std::move(result));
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
        restoreSnapshot(std::move(restored));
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
        restoreSnapshot(std::move(restored));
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
        installSnapshot(std::move(assembly), std::move(display));
        retainProjection();
        baseline_ = currentSnapshot();
        undo_stack_.clear();
        redo_stack_.clear();
        last_transition_.reset();
        ++revision_;
        adoptContent();
        return true;
    }

  protected:
    /**
     * @brief Records the current snapshot as the new clean baseline after a successful save.
     *
     * @details
     * - Dirty state follows the content a save would write. Advancing the baseline means an undo away from the
     *   saved revision is dirty again, while redo back to it is clean; the base clears the flag without announcing.
     */
    void markSaved() override
    {
        baseline_ = currentSnapshot();
        vn::appfw::ContentDocument::markSaved();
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
        return assembly != nullptr && display != nullptr && display->matches(*assembly);
    }

    static kit::AssemblyEditResult noSourceRefusal(const vn::brep::PartId part, const vn::brep::BodyId body)
    {
        kit::AssemblyEditResult refusal;
        refusal.part   = part;
        refusal.body   = body;
        refusal.reason = vn::String::fromUtf8("the document has no B-rep source");
        return refusal;
    }

    Snapshot currentSnapshot() const
    {
        return Snapshot{ assembly_, display_ };
    }

    bool isBaseline(const Snapshot& snapshot) const noexcept
    {
        return snapshot.assembly.get() == baseline_.assembly.get() && snapshot.display.get() == baseline_.display.get();
    }

    /// Upper bound on cached body records for one document; sizes the edit cache to the installed assembly's bodies.
    static constexpr std::size_t kMaxTessellationCacheBodyRecords = 4096u;

    /// Counts distinct source body definitions of @p assembly within the cache record budget.
    [[nodiscard]] static std::size_t tessellationCacheCapacity(const vn::brep::Assembly* assembly) noexcept
    {
        if (assembly == nullptr) {
            return 0u;
        }
        std::size_t count = 0u;
        for (const vn::sptr<const vn::brep::Part>& part : assembly->parts()) {
            if (part == nullptr) {
                continue;
            }
            const std::size_t bodies = part->bodies().size();
            if (count >= kMaxTessellationCacheBodyRecords - std::min(bodies, kMaxTessellationCacheBodyRecords)) {
                return kMaxTessellationCacheBodyRecords;
            }
            count += bodies;
        }
        return std::min(count, kMaxTessellationCacheBodyRecords);
    }

    void installSnapshot(vn::sptr<const vn::brep::Assembly> assembly,
                         vn::sptr<const vn::brep::TessellatedAssembly> display)
    {
        assembly_ = std::move(assembly);
        display_  = std::move(display);
        tessellation_cache_.setCapacity(tessellationCacheCapacity(assembly_.get()));
        recount();
    }

    /// Installs one history snapshot and announces it as clean-baseline or dirty content.
    void restoreSnapshot(Snapshot restored)
    {
        const bool baseline = isBaseline(restored);
        installSnapshot(std::move(restored.assembly), std::move(restored.display));
        last_transition_.reset();
        ++revision_;
        if (baseline) {
            adoptContent();
        }
        else {
            commitChange();
        }
    }

    /// Seeds the edit cache from the installed projection so the first edit reuses every unchanged body.
    void retainProjection()
    {
        if (assembly_ != nullptr && display_ != nullptr) {
            tessellation_cache_.retain(*assembly_, *display_, tessellation_options_);
        }
    }

    /// Recomputes the placed counts shown by the info panel after an installation.
    void recount()
    {
        parts_     = 0u;
        bodies_    = 0u;
        faces_     = 0u;
        edges_     = 0u;
        triangles_ = 0u;
        if (assembly_ == nullptr || display_ == nullptr || display_->model == nullptr ||
            display_->topology == nullptr) {
            return;
        }
        struct PartCounts {
            std::size_t bodies{ 0 };
            std::size_t faces{ 0 };
            std::size_t edges{ 0 };
            std::size_t triangles{ 0 };
        };
        const std::span<const vn::brep::AssemblyBodyRecord> bodies = display_->topology->bodies();
        const std::span<const vn::models::Model::Entry>     entries = display_->model->meshes();
        std::unordered_map<std::uint64_t, PartCounts>       by_part;
        by_part.reserve(assembly_->parts().size());
        for (const vn::brep::AssemblyBodyRecord& record : bodies) {
            const vn::rptr<const vn::brep::Part> part = assembly_->part(record.part);
            const vn::rptr<const vn::brep::Body> body =
              part != nullptr ? part->body(record.body) : vn::rptr<const vn::brep::Body>{};
            if (body == nullptr) {
                continue;
            }
            PartCounts& counts = by_part[record.part.value()];
            ++counts.bodies;
            counts.faces += body->topology().elementCount(vn::brep::ElementKind::Face);
            counts.edges += body->topology().elementCount(vn::brep::ElementKind::Edge);
            for (const std::uint32_t entry : record.entries) {
                if (entry < entries.size() && entries[entry].mesh != nullptr) {
                    counts.triangles += entries[entry].mesh->triangleCount();
                }
            }
        }
        const std::span<const vn::brep::AssemblyNodeRecord> node_records = display_->topology->nodeRecords();
        const std::span<const vn::models::Model::Node>      model_nodes  = display_->model->nodes();
        for (std::size_t index = 0u; index < node_records.size() && index < model_nodes.size(); ++index) {
            const vn::brep::AssemblyNodeRecord& node = node_records[index];
            if (!node.part.isValid()) {
                continue;
            }
            ++parts_;
            const auto found = by_part.find(node.part.value());
            if (found == by_part.end()) {
                continue;
            }
            bodies_ += found->second.bodies;
            faces_ += found->second.faces;
            edges_ += found->second.edges;
            triangles_ += found->second.triangles;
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

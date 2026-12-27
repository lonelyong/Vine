#pragma once

#include "brep_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "Assembly.hpp"
#include "Body.hpp"
#include "Part.hpp"
#include "Topology.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief The element identity transition between two body revisions.
 *
 * @details
 * - `kept` maps every surviving old id to its id in the new revision, `deleted` lists old ids no longer present,
 *   and `created` lists fresh ids with no old identity. The map covers vertices, edges, faces and shells together;
 *   ids are unique across all element tables of a body.
 * - A caller resolves selection through `mapped()`; it never guesses a surviving element from an old ordinal.
 */
class VN_BREP_API ElementMap {
  public:
    /**
     * @brief Constructs an empty map.
     */
    ElementMap();

    /**
     * @brief Constructs a transition map.
     *
     * @param kept Pairs of old id to new id for surviving elements.
     * @param deleted Old ids removed by the edit.
     * @param created Fresh ids created by the edit.
     */
    ElementMap(std::vector<std::pair<ElementId, ElementId>> kept,
               std::vector<ElementId>                        deleted,
               std::vector<ElementId>                        created);

    /**
     * @brief Returns the surviving old-to-new pairs in ascending old-id order.
     *
     * @return Kept pairs; sorted by old id.
     */
    std::span<const std::pair<ElementId, ElementId>> kept() const noexcept;

    /**
     * @brief Returns the deleted old ids in ascending order.
     *
     * @return Deleted ids; sorted.
     */
    std::span<const ElementId> deleted() const noexcept;

    /**
     * @brief Returns the fresh ids in the order the operation created them.
     *
     * @return Created ids.
     */
    std::span<const ElementId> created() const noexcept;

    /**
     * @brief Resolves one old id in the new revision.
     *
     * @param old_id Old element id to resolve.
     * @return The surviving new id, or no value when the element was deleted or was not in the input revision.
     */
    std::optional<ElementId> mapped(ElementId old_id) const noexcept;

    /**
     * @brief Reports whether an old id was deleted.
     *
     * @param old_id Old element id to test.
     * @return true when the id appears in deleted().
     */
    bool wasDeleted(ElementId old_id) const noexcept;

  private:
    std::vector<std::pair<ElementId, ElementId>> kept_;
    std::vector<ElementId>                       deleted_;
    std::vector<ElementId>                       created_;
};

/**
 * @brief The result of one immutable B-rep body edit.
 *
 * @details
 * - `ok` reports whether the operation was accepted; `changed` distinguishes a successful no-op from a new body.
 *   `reason` carries the refusal message when `ok` is false (including cancellation). `body` is the new immutable
 *   revision when changed; `elements` is the complete identity transition for a changed edit.
 */
struct EditResult {
    bool                    ok{ false };      ///< Whether the request was accepted.
    bool                    changed{ false }; ///< Whether a new body revision was produced.
    vn::String              reason;           ///< Refusal message when ok is false.
    vn::sptr<const Body>    body;             ///< New body revision when changed; empty otherwise.
    ElementMap              elements;         ///< Old-to-new element identity map across all kinds.
};

/**
 * @brief Deletes selected faces from an immutable body revision.
 *
 * @details
 * - Every id in @p face_ids must name a face of @p body. Duplicate ids are treated as one request; an unknown or
 *   stale id refuses the whole operation. Removing faces may legitimately turn a closed solid into a shell; a
 *   result that leaves no face is refused rather than returning an empty body.
 * - On success the result carries a new `Body` whose element tables contain the surviving and newly created
 *   vertices, edges, faces and shells with fresh ids above the maximum old id, plus a complete `ElementMap` over
 *   all kinds. The input body is not mutated. A shape element whose preservation cannot be proven by backend shape
 *   identity receives a new id.
 * - In a build without the OpenCASCADE backend the call refuses and leaves the input untouched.
 *
 * @param body     Body revision to edit; borrowed.
 * @param face_ids Face ids to remove.
 * @return The edit result; `ok && changed` when a new revision was produced.
 */
[[nodiscard]] VN_BREP_API EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids);

/**
 * @brief Deletes selected faces from an immutable body revision while reporting progress and observing cancellation.
 *
 * @details
 * - Same result, identity-map and refusal contract as `deleteFaces(body, face_ids)`.
 * - @p progress is consumed by the call: it reports progress across the edit and is polled for cancellation before and
 *   after the backend operation. A cancelled request returns `ok == false` with the cancellation reason and no new
 *   body; the input revision is never mutated.
 *
 * @param body     Body revision to edit; borrowed.
 * @param face_ids Face ids to remove.
 * @param progress Caller-owned progress portion for this edit; empty = unobserved.
 * @return The edit result; `ok && changed` when a new revision was produced.
 */
[[nodiscard]] VN_BREP_API EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids,
                                                 vn::progress::ProgressRange progress);

/**
 * @brief Offsets one planar face of an immutable body revision along its outward normal.
 *
 * @details
 * - `face_id` must name a face of @p body and that face must be planar; @p distance must be finite. A positive
 *   distance moves the face outward (adding material), a negative one moves it inward (removing material), and zero
 *   is an accepted no-op (`ok == true`, `changed == false`, null `body`). The backend feature operation extends or
 *   trims the adjacent faces and unifies coplanar faces it splits, then the complete `Topology` (element tables,
 *   boundary incidence and reverse adjacency) and all-kind `ElementMap` are rebuilt through the shared
 *   shape-to-topology builder. The new revision carries the same `BodyId`; the input body is not mutated.
 * - Unknown/stale/non-face ids, non-planar faces, non-finite distances and backend refusals return a refusal with no
 *   new body. Identity is preserved only where the backend shape identity proves survival; rebuilt elements receive
 *   fresh ids above the old maximum and are reported in the map rather than guessed from ordinals.
 * - In a build without the OpenCASCADE backend the call refuses and leaves the input untouched. This is a
 *   one-planar-face normal offset, not a general surface replacement or boolean/sewing operation.
 *
 * @param body     Body revision to edit; borrowed.
 * @param face_id  Stable id of the planar face to move.
 * @param distance Signed distance along the face's outward normal, in model units; must be finite.
 * @return The edit result; `ok && changed` when a new revision was produced.
 */
[[nodiscard]] VN_BREP_API EditResult offsetFace(const Body& body, ElementId face_id, double distance);

/**
 * @brief Offsets one planar face while reporting progress and observing cancellation.
 *
 * @details
 * - Same contract as `offsetFace(body, face_id, distance)`.
 * - @p progress is consumed by the call and polled before and after the backend operation; a cancelled request
 *   returns `ok == false` with the cancellation reason and no new body.
 *
 * @param body     Body revision to edit; borrowed.
 * @param face_id  Stable id of the planar face to move.
 * @param distance Signed distance along the face's outward normal, in model units; must be finite.
 * @param progress Caller-owned progress portion for this edit; empty = unobserved.
 * @return The edit result; `ok && changed` when a new revision was produced.
 */
[[nodiscard]] VN_BREP_API EditResult offsetFace(const Body& body, ElementId face_id, double distance,
                                                vn::progress::ProgressRange progress);

/**
 * @brief Atomic staged changes to an immutable `Assembly` snapshot.
 *
 * @details
 * - An edit holds a copy of the base snapshot (sharing its definitions, parts and bodies) plus an ordered list of
 *   staged operations. Staging never mutates the base or validates partially; `commit()` applies the operations in
 *   staging order to a draft graph, validates the complete result through the same source invariants tessellation
 *   uses, and returns either one new immutable `Assembly` snapshot or a refusal. Every unchanged definition, part
 *   and body is shared with the base snapshot.
 * - Body-level replacements are grouped per part, so several body edits in one transaction produce one new `Part`
 *   definition and leave all other bodies shared. Whole-definition operations (`setPart`, `removePart`,
 *   `setDefinition`, `removeDefinition`, `setRoot`) cover product-structure changes; a later operation for the same
 *   identity replaces the earlier staged state.
 * - A transaction is directional editing, not a live document: it owns no undo, selection or display. Its owner
 *   installs the committed snapshot and paired projection together, or discards the result on refusal.
 */
class VN_BREP_API AssemblyEdit {
  public:
    /**
     * @brief The outcome of one `commit()` call.
     *
     * @details
     * - `ok && changed` is the only result carrying a new snapshot. A refusal leaves `assembly` null and states why
     *   in `reason`; a transaction with no staged operation succeeds with `changed == false` and a null snapshot.
     */
    struct CommitResult {
        bool                     ok{ false };      ///< Whether the staged operations formed a valid snapshot.
        bool                     changed{ false }; ///< Whether at least one operation produced a new snapshot.
        vn::String               reason;           ///< Refusal message when ok is false; empty otherwise.
        vn::sptr<const Assembly> assembly;         ///< New immutable snapshot when ok && changed; null otherwise.
    };

  public:
    /**
     * @brief Starts a transaction over @p base.
     *
     * @param base Base snapshot copied by value (definitions, parts and bodies remain shared); not modified.
     */
    explicit AssemblyEdit(const Assembly& base);

    ~AssemblyEdit();

    AssemblyEdit(const AssemblyEdit&)            = delete;
    AssemblyEdit& operator=(const AssemblyEdit&) = delete;

    /**
     * @brief Moves a staged transaction, leaving @p other without a base; assign or destroy it before reuse.
     *
     * @param other Transaction to move from.
     */
    AssemblyEdit(AssemblyEdit&& other) noexcept;

    /// Moves a transaction into this one, replacing its staged state.
    AssemblyEdit& operator=(AssemblyEdit&& other) noexcept;

  public:
    /**
     * @brief Stages a replacement revision for one existing body definition inside a part.
     *
     * @details
     * - The operation replaces only the named `BodyId` within the part definition it finds when the operation is
     *   applied during commit; every other body of that part stays shared. The revision must be non-null and carry
     *   the same `BodyId` as @p body. Multiple replacements of different bodies in one part produce one new `Part`.
     *
     * @param part     Stable id of the part definition to edit.
     * @param body     Stable id of the body definition inside @p part.
     * @param revision Replacement immutable body revision; borrowed by value as an owning handle only on commit.
     */
    void replaceBody(PartId part, BodyId body, vn::sptr<const Body> revision);

    /**
     * @brief Stages adding or replacing one whole part definition by its stable `PartId`.
     *
     * @details
     * - Staging a whole part discards any earlier body replacements staged for that part id; operations staged later
     *   apply to the new definition. The part definition must be non-null with a valid id when committed.
     *
     * @param part Part definition to install; borrowed by value as an owning handle only on commit.
     */
    void setPart(vn::sptr<const Part> part);

    /**
     * @brief Stages removal of one part definition by stable id.
     *
     * @details
     * - The id must name a part in the draft when the operation is applied; final validation refuses the commit
     *   while any occurrence still references it.
     *
     * @param part Stable part definition id to remove.
     */
    void removePart(PartId part);

    /**
     * @brief Stages adding or replacing one whole shared assembly definition by its stable `AssemblyId`.
     *
     * @details
     * - Replacing a definition replaces its occurrences as one value; definitions that reference it by id observe the
     *   new definition without copying it. The definition must be non-null with a valid id when committed.
     *
     * @param definition Assembly definition to install; borrowed by value as an owning handle only on commit.
     */
    void setDefinition(vn::sptr<const AssemblyDefinition> definition);

    /**
     * @brief Stages removal of one assembly definition by stable id.
     *
     * @details
     * - The id must name a definition in the draft when the operation is applied; final validation refuses removal
     *   of the root or of a definition still referenced by another occurrence.
     *
     * @param definition Stable assembly definition id to remove.
     */
    void removeDefinition(AssemblyId definition);

    /**
     * @brief Stages the root assembly definition id of the committed snapshot.
     *
     * @details
     * - The id must be valid and name a definition present after all staged operations; final validation refuses
     *   otherwise.
     *
     * @param root Stable root assembly definition id.
     */
    void setRoot(AssemblyId root);

    /**
     * @brief Validates and materialises the staged snapshot without consuming the transaction.
     *
     * @details
     * - Operations apply in staging order to a draft copy of the base graph. A body replacement patches the part
     *   definition current at that point; a whole-part set replaces any pending body patches for that id.
     *   The final snapshot is checked for valid stable ids, unique definitions/parts/bodies/elements, occurrence
     *   targets and acyclic definition references before it is returned.
     * - The base snapshot is validated as well; a malformed base refuses even an empty transaction. Calling `commit()`
     *   multiple times returns equal snapshots sharing unchanged definition/part/body objects.
     *
     * @return The commit result; `ok && changed` carries the one new snapshot, a refusal carries no snapshot.
     */
    [[nodiscard]] CommitResult commit() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

VN_BREP_NS_END

#pragma once

#include "brep_global.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "Source.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief The element identity transition between two body revisions.
 *
 * @details
 * - `kept` maps every surviving old id to its id in the new revision, `deleted` lists old ids no longer present,
 *   and `created` lists fresh ids with no old identity. The map covers faces and edges together; ids are unique
 *   across both tables of a body.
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
 *   `reason` carries the refusal message when `ok` is false. `body` is the new immutable revision when changed;
 *   `elements` is the complete identity transition for a changed edit.
 */
struct EditResult {
    bool                    ok{ false };      ///< Whether the request was accepted.
    bool                    changed{ false }; ///< Whether a new body revision was produced.
    vn::String              reason;           ///< Refusal message when ok is false.
    vn::sptr<const Body>    body;             ///< New body revision when changed; empty otherwise.
    ElementMap              elements;         ///< Old-to-new face/edge identity map.
};

/**
 * @brief Deletes selected faces from an immutable body revision.
 *
 * @details
 * - Every id in @p face_ids must name a face of @p body. Duplicate ids are treated as one request; an unknown or
 *   stale id refuses the whole operation. Removing faces may legitimately turn a closed solid into a shell; a
 *   result that leaves no face is refused rather than returning an empty body.
 * - On success the result carries a new `Body` whose topology table contains the surviving and newly created
 *   elements with fresh ids above the maximum old id, plus a complete `ElementMap`. The input body is not
 *   mutated. A shape element whose preservation cannot be proven by backend shape identity receives a new id.
 * - In a build without the OpenCASCADE backend the call refuses and leaves the input untouched.
 *
 * @param body     Body revision to edit; borrowed.
 * @param face_ids Face ids to remove.
 * @return The edit result; `ok && changed` when a new revision was produced.
 */
[[nodiscard]] VN_BREP_API EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids);

VN_BREP_NS_END

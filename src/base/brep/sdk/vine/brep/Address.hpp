#pragma once

#include "brep_global.hpp"

#include <compare>

#include "Assembly.hpp"
#include "Body.hpp"
#include "Part.hpp"
#include "Topology.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Identity of one body definition placed by an occurrence path.
 *
 * @details
 * - The occurrence path distinguishes placements of a shared definition; `part`/`body` identify the source
 *   definition/body the placed body belongs to. One value names both a placed body (body selection/export) and the
 *   owner context of every element inside it, so a consumer stores the occurrence path once per placed body instead
 *   of repeating it per element.
 * - A valid placed body names a part occurrence placement, so `occurrence` is non-empty and both definition ids are
 *   valid for a body reached through the root assembly. The value itself does not validate against a snapshot; it is
 *   resolved by comparing ids and occurrence path with that snapshot.
 */
struct PlacedBody {
    OccurrencePath occurrence; ///< Occurrence path from the assembly root to the placed part instance.
    PartId         part;       ///< Stable source part definition id.
    BodyId         body;       ///< Stable source body definition id inside @ref part.

    friend bool operator==(const PlacedBody&, const PlacedBody&) = default;

    friend auto operator<=>(const PlacedBody&, const PlacedBody&) = default;
};

/**
 * @brief One occurrence-qualified source element address: placed body plus kind and stable element id.
 *
 * @details
 * - The address never stores a display ordinal, model-node index or table position: ordinal-to-element resolution
 *   belongs to the display map and is revision-local, while occurrence path plus stable source ids survive edits
 *   and projection rebuilds.
 * - `kind` selects the `ElementKind` table of the addressed body's `Topology`; `element` is the body-unique stable
 *   `ElementId` inside that table.
 */
struct ElementAddress {
    PlacedBody  owner{};                     ///< Placed body that owns the element.
    ElementKind kind{ ElementKind::Face };   ///< Source element kind of @ref element.
    ElementId   element;                     ///< Stable source element id inside @ref owner.

    friend bool operator==(const ElementAddress&, const ElementAddress&) = default;

    friend auto operator<=>(const ElementAddress&, const ElementAddress&) = default;
};

VN_BREP_NS_END

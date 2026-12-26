#pragma once

#include "brep_global.hpp"

#include <compare>

#include "Assembly.hpp"
#include "Body.hpp"
#include "Part.hpp"
#include "Topology.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Owner context of one source element: placed occurrence plus stable part/body definition ids.
 *
 * @details
 * - The occurrence path distinguishes placements of a shared definition; `part`/`body` identify the source
 *   definition/body the element belongs to. The context is a source value shared by any consumer that addresses
 *   an element inside an expanded product structure; a display placement or a selection group stores it once and
 *   reuses it for all its elements instead of repeating the occurrence path per element.
 * - A valid owner names a part occurrence placement, so `occurrence` is non-empty and both definition ids are valid
 *   for an element reached through the root assembly. The value itself does not validate against a snapshot; it is
 *   resolved by comparing ids and occurrence path with that snapshot.
 */
struct ElementOwner {
    OccurrencePath occurrence; ///< Occurrence path from the assembly root to the placed part instance.
    PartId         part;       ///< Stable source part definition id.
    BodyId         body;       ///< Stable source body definition id inside @ref part.

    friend bool operator==(const ElementOwner&, const ElementOwner&) = default;

    friend auto operator<=>(const ElementOwner&, const ElementOwner&) = default;
};

/**
 * @brief One occurrence-qualified source element address: owner context plus kind and stable element id.
 *
 * @details
 * - The address never stores a display ordinal, model-node index or table position: ordinal-to-element resolution
 *   belongs to the display map and is revision-local, while occurrence path plus stable source ids survive edits
 *   and projection rebuilds.
 * - `kind` selects the `ElementKind` table of the addressed body's `Topology`; `element` is the body-unique stable
 *   `ElementId` inside that table.
 */
struct ElementAddress {
    ElementOwner owner{};                             ///< Occurrence/part/body context of the element.
    ElementKind  kind{ ElementKind::Face };           ///< Source element kind of @ref element.
    ElementId    element;                             ///< Stable source element id inside @ref owner.

    friend bool operator==(const ElementAddress&, const ElementAddress&) = default;

    friend auto operator<=>(const ElementAddress&, const ElementAddress&) = default;
};

VN_BREP_NS_END

#pragma once

#include <cstdint>
#include <limits>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

namespace robotstudio::detail
{

/**
 * @brief The declared domain of one RGBA channel: a byte, so `[0, 255]` with both ends admitted.
 *
 * @details
 * - ONE definition for the four declarations that state it (create and recolour), and the same numbers
 *   colorFromArguments() hands `vn::Color` as a `std::uint8_t`: the declaration refuses what the cast could not hold
 *   (`G1`, `G6`).
 * - The upper end is the receiving type's own maximum, so the declaration and the conversion cannot drift.
 *
 * @return The interval an RGBA channel parameter declares.
 */
inline vn::appfw::CommandNumberInterval channelInterval()
{
    return vn::appfw::CommandNumberInterval{
        .lower = vn::appfw::CommandNumberBound{ 0.0, false },
        .upper = vn::appfw::CommandNumberBound{ static_cast<double>(std::numeric_limits<std::uint8_t>::max()), false },
    };
}

/**
 * @brief The linear RGBA colour four `red`/`green`/`blue`/`alpha` arguments state.
 *
 * @details
 * - The four channels are whole numbers a byte can hold, the spelling the material panel's fields and the reference
 *   builder's create dialog both use; `vn::Color` decodes them from sRGB to the linear `Colorf` the model stores, so the
 *   colour a user picks is the colour the renderer draws (`G4`).
 * - One read for both the create and the recolour command, so the two cannot convert the same four fields differently
 *   (`G6`).
 * - The CALL is what guarantees the read: every command that reaches here declares the four channels (presence by
 *   `required`, or by the opaque-white default) and their domain as channelInterval(), so this function converts and
 *   never re-checks (`appfw-command-constraints.md` C1).
 *
 * @param arguments The call's arguments, already admitted by its declaration.
 * @return The colour.
 */
vn::Colorf colorFromArguments(const vn::appfw::CommandArguments& arguments);

} // namespace robotstudio::detail

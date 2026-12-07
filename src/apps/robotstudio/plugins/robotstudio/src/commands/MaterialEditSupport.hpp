#pragma once

#include <cstdint>
#include <optional>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/appfw/CommandArguments.hpp>

namespace robotstudio::detail
{

/**
 * @brief The linear RGBA colour four `red`/`green`/`blue`/`alpha` arguments state.
 *
 * @details
 * - The four channels are whole numbers in 0..255, the spelling the material panel's fields and the reference builder's
 *   create dialog both use; `vn::Color` decodes them from sRGB to the linear `Colorf` the model stores, so the colour a
 *   user picks is the colour the renderer draws (`G4`).
 * - One read for both the create and the recolour command, so the two cannot convert the same four fields differently
 *   (`G6`).
 *
 * @param arguments The call's arguments.
 * @return The colour, or nothing when a channel is missing or outside 0..255.
 */
inline std::optional<vn::Colorf> colorFromArguments(const vn::appfw::CommandArguments& arguments)
{
    const auto red   = arguments.value<int>(u8"red");
    const auto green = arguments.value<int>(u8"green");
    const auto blue  = arguments.value<int>(u8"blue");
    const auto alpha = arguments.value<int>(u8"alpha");
    if (!red.has_value() || !green.has_value() || !blue.has_value() || !alpha.has_value()) {
        return std::nullopt;
    }
    const auto in_byte = [](int channel) { return channel >= 0 && channel <= 255; };
    if (!in_byte(*red) || !in_byte(*green) || !in_byte(*blue) || !in_byte(*alpha)) {
        return std::nullopt;
    }
    return vn::Color(static_cast<std::uint8_t>(*red), static_cast<std::uint8_t>(*green), static_cast<std::uint8_t>(*blue),
                     static_cast<std::uint8_t>(*alpha))
      .toLinear();
}

} // namespace robotstudio::detail

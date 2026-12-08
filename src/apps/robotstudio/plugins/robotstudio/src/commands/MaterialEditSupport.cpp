#include "MaterialEditSupport.hpp"

#include <cstdint>
#include <optional>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/appfw/CommandArguments.hpp>

namespace robotstudio::detail
{

std::optional<vn::Colorf> colorFromArguments(const vn::appfw::CommandArguments& arguments)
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

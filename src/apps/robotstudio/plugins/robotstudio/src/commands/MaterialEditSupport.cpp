#include "MaterialEditSupport.hpp"

#include <cstdint>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/appfw/CommandArguments.hpp>

namespace robotstudio::detail
{

vn::Colorf colorFromArguments(const vn::appfw::CommandArguments& arguments)
{
    const int red   = *arguments.value<int>(u8"red");
    const int green = *arguments.value<int>(u8"green");
    const int blue  = *arguments.value<int>(u8"blue");
    const int alpha = *arguments.value<int>(u8"alpha");
    return vn::Color(static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green), static_cast<std::uint8_t>(blue),
                     static_cast<std::uint8_t>(alpha))
      .toLinear();
}

} // namespace robotstudio::detail

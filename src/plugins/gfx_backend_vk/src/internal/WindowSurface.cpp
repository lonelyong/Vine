#include <vine/backend_vk/internal/WindowSurface.hpp>

#include <algorithm>
#include <limits>

#include <volk.h>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/**
 * @brief How well one surface format pair fits this backend: 2 = 8-bit sRGB, 1 = some sRGB colour space, 0 = anything.
 *
 * THE PASSES WRITE LINEAR AND THE TARGET FORMAT CARRIES THE TRANSFER FUNCTION (see `RenderTarget::ColorFormat` and
 * `ADR-2026-11-26-linear-light-is-encoded-by-the-target-format`): an off-screen 8-bit target stores linear bytes and
 * nothing encodes into it, so a window is the one place that encoding can happen - an `*_SRGB` pair is what puts the
 * same linear light on screen at the right brightness. A surface that offers none still presents in what it lists.
 */
constexpr int formatRank(const VkSurfaceFormatKHR offered) noexcept
{
    if (offered.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
        return 0;
    }
    return offered.format == VK_FORMAT_B8G8R8A8_SRGB || offered.format == VK_FORMAT_R8G8B8A8_SRGB ? 2 : 1;
}

} // namespace

SurfaceSwapchain surfaceSwapchain(const VkSurfaceCapabilitiesKHR& capabilities,
                                  const std::span<const VkSurfaceFormatKHR> formats,
                                  const std::uint32_t wanted_width,
                                  const std::uint32_t wanted_height) noexcept
{
    SurfaceSwapchain shape{};
    shape.transform = capabilities.currentTransform;
    if (formats.empty()) {
        shape.refusal = SurfaceRefusal::NoFormats;
        return shape;
    }

    // THE SURFACE'S ORDER IS ITS PREFERENCE, narrowed by what the engine's linear shading wants a window to decode:
    // the FIRST pair of the HIGHEST rank wins - an 8-bit sRGB pair beats any other sRGB colour space, which beats what
    // the surface listed first, and within one rank the earlier entry wins. One scan states the priority as the value
    // it is; the two scans this replaces (an sRGB one, then an 8-bit one overriding it) said the same thing through
    // loop order, so a third tier could only be added by reasoning about where to insert it.
    shape.format  = formats.front();
    int best_rank = formatRank(shape.format);
    for (const VkSurfaceFormatKHR& offered : formats) {
        const int rank = formatRank(offered);
        if (rank > best_rank) {
            shape.format = offered;
            best_rank    = rank;
        }
    }
    // THE UNDEFINED SENTINEL IS "NO PREFERRED FORMAT", NOT A FORMAT: a surface may answer with one entry
    // whose format is UNDEFINED meaning the application chooses, and `VkSwapchainCreateInfoKHR::imageFormat` may not be
    // UNDEFINED - so the classic 8-bit pair is chosen here, the same one vk-bootstrap falls back to.
    if (shape.format.format == VK_FORMAT_UNDEFINED) {
        shape.format = VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    }

    // EXTENT: a windowed surface states one (and follows it); a free one takes the announced size.
    if (capabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        shape.extent = capabilities.currentExtent;
    }
    else {
        const std::uint32_t announced_width  = wanted_width > 0U ? wanted_width : 64U;
        const std::uint32_t announced_height = wanted_height > 0U ? wanted_height : 64U;
        shape.extent.width  = std::clamp(announced_width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        shape.extent.height = std::clamp(announced_height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    }
    if (shape.extent.width == 0U || shape.extent.height == 0U) {
        shape.refusal = SurfaceRefusal::ZeroExtent;
        return shape;
    }

    // ONE IMAGE PRESENTING WHILE THE NEXT IS DRAWN, inside the range the surface states (`maxImageCount` 0 = no cap).
    shape.image_count = capabilities.minImageCount + 1U;
    if (capabilities.maxImageCount > 0U && shape.image_count > capabilities.maxImageCount) {
        shape.image_count = capabilities.maxImageCount;
    }

    shape.composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0U) {
        // Take the first supported mode rather than failing: the picture is the same. The LAST arm needs no test of
        // its own: the surface states at least one mode (Vulkan requires it), so with OPAQUE, POST and PRE all
        // absent the one bit left is INHERIT - a mode it supports.
        const VkCompositeAlphaFlagsKHR supported = capabilities.supportedCompositeAlpha;
        shape.composite_alpha = (supported & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0U ? VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
                                : (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0U ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR
                                                                                                : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }

    // THE ONE ANSWER THAT IS A REFUSAL: every pass this backend records draws into the window's image, so a
    // surface whose images are not colour attachments has no window target - said here, once, instead of surfacing as
    // a `vkCreateSwapchainKHR` failure whose sentence names no cause.
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0U) {
        shape.refusal = SurfaceRefusal::NoColorUsage;
        return shape;
    }
    return shape;
}

vn::String surfaceRefusalSentence(const SurfaceRefusal refusal)
{
    switch (refusal) {
    case SurfaceRefusal::NoFormats:
        return vn::String(u8"vk: the window surface offers no formats");
    case SurfaceRefusal::ZeroExtent:
        return vn::String(u8"vk: the window surface has a zero extent");
    case SurfaceRefusal::NoColorUsage:
        return vn::String(u8"vk: the window surface's images cannot be drawn into (its supportedUsageFlags has no "
                          u8"VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)");
    case SurfaceRefusal::None:
        break; // not a refusal, so no sentence (see the header)
    }
    return vn::String{};
}

VN_BACKEND_VK_NS_END

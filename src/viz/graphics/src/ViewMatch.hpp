#pragma once

#include <cstdint>

#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/View.hpp>
#include <vine/graphics/Viewport.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief Compares the complete camera value two view memos key on.
 *
 * @details
 * - THE KEY IS THE WHOLE VALUE, not a product of two fields: a product-only key once served one view's billboard to
 *   another view whose `view` or `up` differed (see the class notes on the memos and
 *   `../bugs/graphics-scene-memo-key-missing-view-basis.md`).
 * - One spelling for the legacy command memo, the batch selection payload cache and the batch source memo, so a field
 *   added to `CameraSnapshot` cannot be remembered by one cache and forgotten by another.
 *
 * @param left  First camera value.
 * @param right Camera value to compare against.
 * @return true when every field is equal.
 */
inline bool sameViewCamera(const vn::graphics::CameraSnapshot& left, const vn::graphics::CameraSnapshot& right) noexcept
{
    return left.present == right.present && left.view == right.view && left.projection == right.projection &&
           left.eye == right.eye && left.target == right.target && left.up == right.up;
}

/**
 * @brief Compares the complete device-pixel viewport rectangle.
 *
 * @param left  First rectangle.
 * @param right Rectangle to compare against.
 * @return true when every field is equal.
 */
inline bool sameViewViewport(const vn::graphics::Viewport& left, const vn::graphics::Viewport& right) noexcept
{
    return left.x == right.x && left.y == right.y && left.width == right.width && left.height == right.height;
}

/**
 * @brief Answers whether one view-memo entry may serve @p view's camera, viewport (when sensitive) and layer mask.
 *
 * @param entry_camera          Camera value the entry was stored for.
 * @param entry_viewport        Viewport rectangle the entry was stored for.
 * @param entry_layer_mask      Layers the entry draws.
 * @param entry_viewport_used   Whether the entry depends on the device-pixel rectangle.
 * @param view                  Query view.
 * @return true when the view half of the memo key matches.
 */
inline bool matchesViewSelection(const vn::graphics::CameraSnapshot& entry_camera,
                                 const vn::graphics::Viewport&       entry_viewport,
                                 const std::uint32_t                 entry_layer_mask,
                                 const bool                          entry_viewport_used,
                                 const vn::graphics::View&           view) noexcept
{
    return entry_layer_mask == view.layer_mask &&
           (!entry_viewport_used || sameViewViewport(entry_viewport, view.viewport)) &&
           sameViewCamera(entry_camera, view.camera);
}

} // namespace detail

VN_GRAPHICS_NS_END

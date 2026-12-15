#pragma once
#include "graphics_global.hpp"

#include <cstdint>

VN_GRAPHICS_NS_BEGIN

/**
 * @brief How triangles are rasterised: filled, as their edges, or as their vertices.
 *
 * @details
 * - The one rasterisation choice a viewer makes in its menus - "shaded", "wireframe", "points" - and
 *   it is a RASTERISER state rather than a shading one: the same geometry, the same program and the
 *   same lights produce outlines instead of surfaces.
 * - It is declared at the scope that owns the intent: a StateNode sets it for its subtree (the
 *   CONTENT's own look), and a pass overrides it for everything it draws
 *   (PassDesc::state.polygonMode - a VIEWING decision, which "wireframe" is).
 * - ADDING AN ENUMERATOR IS A BACKEND QUESTION, NOT ONLY AN SDK ONE: what a mode means to a device
 *   (a fill / line / point rasterisation mode, plus the dynamic-state command that announces it) is the
 *   backend's mapping, and a device that cannot draw lines reports it rather than serving a filled picture.
 */
enum class PolygonMode : std::uint8_t
{
    Fill,  // Filled polygons (the default).
    Line,  // Wireframe outlines.
    Point, // Points at the polygon vertices.
};

VN_GRAPHICS_NS_END

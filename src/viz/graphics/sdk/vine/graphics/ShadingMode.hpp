#pragma once
#include "graphics_global.hpp"

#include <cstdint>

VN_GRAPHICS_NS_BEGIN

/**
 * @brief What a chain's picture MEANS: the viewing mode of a viewer (see PassChain::setShadingMode).
 *
 * @details
 * - Every mode is the SAME built-in forward program text with one `#define` (see BuiltinShaders),
 *   applied as the PICTURE pass' program override - the pass that turns geometry into the picture - and
 *   Wireframe adds that pass' rasterisation mode on top. A mode is therefore a PASS PROPERTY: one the
 *   current chain can express costs an override and never a rebuild, and that is what makes switching
 *   modes interactive.
 * - IT IS DECLARED AT BUILD TIME AND SWITCHED AT RUNTIME. What a chain can express is the CHAIN'S OWN answer
 *   (PassChain::canExpress): a mode other than Lit lands on the pass that turns geometry into the picture, and a
 *   Deferred picture - a fullscreen lighting pass over a G-buffer - has no geometry left to shade, so it expresses
 *   Lit (the absent override) and nothing else. A non-Lit mode asked of such a picture is REFUSED, never repaired
 *   into a forward one; a caller that has to know before it builds asks the BUILDER about the path it is about to
 *   build (`BuiltinPipeline::canExpress`), which is the same rule read from the request side.
 * - PassChain::setShadingMode() is the live switch among the modes a chain can express - one override on the picture
 *   pass, never a rebuild. PassChain::restyle() is how a viewer states a mode together with the rest of the picture's
 *   style (`PictureStyle`), as one plan.
 * - It lives here (rather than on a view) because a mode is a property of the chain that draws the
 *   picture: the chain owns the picture pass the override lands on, and two views drawn by two
 *   chains can be showing two different modes at once.
 */
enum class ShadingMode : std::uint8_t
{
    Lit,       // The full shading: ambient + directional lights + specular.
    Flat,      // The same lighting with the per-FACE normal (faceted surfaces, no vertex normals read).
    Unlit,     // The surface colour alone (material / map / vertex colour), no light term.
    Normals,   // View-space normals as colour: which way each surface faces.
    Wireframe, // Edges only (PassDesc::state.polygonMode), in the surface's own colour.
};

VN_GRAPHICS_NS_END

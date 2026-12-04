#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/math/Vector2.hpp>
#include <vine/raw_ptr.hpp>

#include "CameraSnapshot.hpp"
#include "RayIntersection.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class Scene;

/**
 * @brief Answers one question - what element of the scene is under this pixel - as a value built from live facts.
 *
 * @details
 * - FOUR FACTS, NO STORED STATE (`G1` `G10`): the camera to aim with, the scene to query, the pixel extent the
 *   pointer's coordinates are expressed in, and the picture the user is looking at when it is not the live camera
 *   (see CameraSnapshot). Nothing here is cached, so there is no copy to keep in step with a camera that moved or a
 *   scene that was rebuilt: a caller builds one per question (`ToolContext::picker()` answers one per call).
 * - THE PIXEL IS THE EVENT'S OWN (`graphics-navigation.md` §2.6): the position is a pixel index whose sample is its
 *   centre, so the conversion samples `x + 0.5` over the extent. The extent must be the one the EVENTS were stated
 *   in - the same number a manipulator is given by `CameraManipulator::onResize` - which is what keeps the pick and
 *   the camera on one unit (P1 of the interaction design).
 * - THE PRESENTED PICTURE WINS (`graphics-scene.md` §3.5, `graphics-threading.md` N17): when the value carries a
 *   snapshot, the ray is built from it; otherwise from the live camera. A pick aimed with a camera one frame ahead
 *   of the picture selects what the previous picture showed, which at a low frame rate is the wrong element.
 * - THE HIT IS THE EXISTING ANSWER: `RayIntersectionResult`, triangle index included, because a pick is one ray and
 *   one answer rather than a query language.
 *
 * @note
 * - A PICK IS NOT A SELECTION: which element a hit means and what the selection then is belongs to the caller
 *   (`graphics-scene.md` §2.6), and the layer mask is a parameter because the caller knows what it must not pick
 *   (its own highlight overlay) - the framework adds no bits.
 * - A DEAD INPUT ANSWERS A MISS, never an assertion: a null camera, a null scene or an extent with a non-positive
 *   side has nothing to ask, so `hit` stays false.
 */
class VN_GRAPHICS_API Picker {
  public:
    /**
     * @brief Builds a picker from the facts it reads (all borrowed, no copy of any of them beyond the snapshot).
     *
     * @param camera          Camera the ray is built from when no presented picture is given (borrowed).
     * @param scene           Scene the ray is tested against (borrowed).
     * @param pixel_extent    Extent the pointer's coordinates are expressed in; a non-positive side makes every
     *                        pick a miss.
     * @param presented       The picture the user sees, when it is not the live camera; empty to use @p camera.
     */
    Picker(raw_ptr<Camera> camera, raw_ptr<Scene> scene, vn::math::Vec2i pixel_extent, CameraSnapshot presented = {}) noexcept;

  public:
    /**
     * @brief Tests what the picture under pixel (@p x, @p y) shows, as one scene ray query.
     *
     * @details
     * - The position is sampled at its centre (`x + 0.5`) and divided by the extent, in the unit the events (and
     *   the extent) are stated in.
     * - The presented snapshot is used when the value carries one; otherwise the live camera builds the ray.
     * - Only triangle primitives are surfaces (a pick selects surfaces, not edges - see Primitive), and a node that
     *   is not visible is not under the cursor either, exactly as the collection reads it.
     *
     * @param x          Pixel index on the picture's x axis, in the extent's unit.
     * @param y          Pixel index on the picture's y axis, in the extent's unit.
     * @param layer_mask Layers this query picks; #kAllLayers picks everything visible (the caller's mask is used
     *                   verbatim, with no framework bits added).
     * @return The nearest hit of that ray, or a result whose `hit` is false when nothing is there.
     */
    [[nodiscard]] RayIntersectionResult pick(double x, double y, std::uint32_t layer_mask = kAllLayers) const;

  private:
    /// The camera a pick aims with when no presented picture is given; borrowed.
    raw_ptr<Camera> camera_ = nullptr;
    /// The scene a pick queries; borrowed.
    raw_ptr<Scene> scene_ = nullptr;
    /// Pixels across (x) and down (y) the picture, in the unit the pointer's coordinates arrive in.
    vn::math::Vec2i pixel_extent_{};
    /// The picture the user is looking at when it is not the live camera; empty to aim with camera_.
    CameraSnapshot presented_{};
};

VN_GRAPHICS_NS_END

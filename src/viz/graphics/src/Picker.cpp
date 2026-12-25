#include <vine/graphics/Picker.hpp>

#include <cmath>
#include <optional>

#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Scene.hpp>

VN_GRAPHICS_NS_BEGIN

Picker::Picker(rptr<Camera> camera, rptr<Scene> scene, vn::math::Vec2i pixel_extent, CameraSnapshot presented) noexcept
  : camera_(camera)
  , scene_(scene)
  , pixel_extent_(pixel_extent)
  , presented_(presented)
{}

RayIntersectionResult Picker::pick(double x, double y, std::uint32_t layer_mask) const
{
    if (scene_ == nullptr || pixel_extent_.x <= 0 || pixel_extent_.y <= 0) {
        return RayIntersectionResult{}; // no scene, or no picture: nothing under a pixel that is not on a picture
    }

    // The pixel's SAMPLE is its centre (graphics-navigation.md 2.6), and the division is by the extent the events
    // were stated in - never a second, derived size.
    const vn::math::Vec2d screen01{ (x + 0.5) / static_cast<double>(pixel_extent_.x),
                                    (y + 0.5) / static_cast<double>(pixel_extent_.y) };

    if (presented_.present) {
        const std::optional<vn::geom::spatial::Rayd> ray = presented_.screenRay(screen01);
        if (!ray.has_value()) {
            return RayIntersectionResult{}; // the presented picture holds no usable camera
        }
        return RayIntersection::intersectScene(*ray, scene_, layer_mask);
    }

    if (camera_ == nullptr) {
        return RayIntersectionResult{};
    }
    return RayIntersection::intersectScene(camera_->screenToWorldRay(screen01), scene_, layer_mask);
}


LineIntersectionResult Picker::pickLine(double x, double y, double tolerance_pixels, std::uint32_t layer_mask) const
{
    if (scene_ == nullptr || pixel_extent_.x <= 0 || pixel_extent_.y <= 0 || tolerance_pixels < 0.0) {
        return LineIntersectionResult{};
    }

    const vn::math::Vec2d screen01{ (x + 0.5) / static_cast<double>(pixel_extent_.x),
                                    (y + 0.5) / static_cast<double>(pixel_extent_.y) };
    CameraSnapshot       live_snapshot;
    const CameraSnapshot* picture = nullptr;
    if (presented_.present) {
        picture = &presented_;
    }
    else if (camera_ != nullptr) {
        live_snapshot = CameraSnapshot::of(*camera_);
        picture       = &live_snapshot;
    }
    if (picture == nullptr) {
        return LineIntersectionResult{};
    }
    const std::optional<vn::geom::spatial::Rayd> ray = picture->screenRay(screen01);
    if (!ray.has_value()) {
        return LineIntersectionResult{};
    }

    const double m11 = std::abs(picture->projection.element(1, 1));
    if (!(m11 > 1e-12)) {
        return LineIntersectionResult{};
    }
    LinePickTolerance tolerance;
    if (std::abs(picture->projection.element(3, 2)) <= 1e-12) {
        // Orthographic: one pixel is a fixed world length (the window height divided by the picture height).
        tolerance.constant = (2.0 / m11) / static_cast<double>(pixel_extent_.y) * tolerance_pixels;
    }
    else {
        // Perspective: one pixel subtends 2 / (m11 * height) radians, so the world radius grows with ray distance.
        tolerance.per_distance = (2.0 / (m11 * static_cast<double>(pixel_extent_.y))) * tolerance_pixels;
    }
    return RayIntersection::intersectSceneLine(*ray, scene_, tolerance, layer_mask);
}

VN_GRAPHICS_NS_END

#include <vine/graphics/Picker.hpp>

#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Scene.hpp>

VN_GRAPHICS_NS_BEGIN

Picker::Picker(raw_ptr<Camera> camera, raw_ptr<Scene> scene, vn::math::Vec2i pixel_extent, CameraSnapshot presented) noexcept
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
        Vec3d origin;
        Vec3d direction;
        if (!presented_.screenRay(screen01, origin, direction)) {
            return RayIntersectionResult{}; // the presented picture holds no usable camera
        }
        return RayIntersection::intersectScene(vn::geom::spatial::Rayd(vn::math::Point3d(origin.x, origin.y, origin.z), direction), scene_, layer_mask);
    }

    if (camera_ == nullptr) {
        return RayIntersectionResult{};
    }
    return RayIntersection::intersectScene(camera_->screenToWorldRay(screen01), scene_, layer_mask);
}

VN_GRAPHICS_NS_END

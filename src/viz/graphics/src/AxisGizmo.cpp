#include <vine/graphics/AxisGizmo.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraMirror.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Scene.hpp>

#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(AxisGizmo, Object);

namespace
{

/// Ambient floor of the marker's own rig: an arrow's colour stays readable where the key light does not reach.
constexpr float kAmbientIntensity = 0.45f;
/// Key light of the marker's own rig: enough shading to read a shaft as a cylinder and a tip as a cone.
constexpr float kKeyIntensity = 0.75f;
/// Half extent of the marker's initial square framing window; rebuild() refits it to the actual marker bounds.
constexpr double kDefaultHalfExtent = 1.05;
/// Extra framing room over the marker's bounding radius so the outer edges are not clipped by anti-aliasing.
constexpr double kFramingSafety = 1.01;
/// Orthographic framing depth range around the marker.
constexpr double kNearPlane = 0.05;
constexpr double kFarPlane  = 20.0;

} // namespace

AxisGizmo::AxisGizmo()
{
    // Framing camera: square orthographic view of the unit marker. The view orientation is overwritten every frame
    // by Orientation mirroring; the window is re-anchored to the marker's projected bounding box each frame so the
    // marker touches the bottom-left edges of its box instead of floating in square padding.
    camera_ = vn::make_shared<Camera>();
    camera_->lookAt(vn::math::Vec3d(0.0, 0.0, 3.3), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera_->setOrthographic(-kDefaultHalfExtent, kDefaultHalfExtent, -kDefaultHalfExtent, kDefaultHalfExtent, kNearPlane, kFarPlane);
    // The picture's shape is the camera's (see Camera), and the box this camera frames is a SQUARE
    // (see onSurfaceResized) - so it is 1:1, stated here where the camera is configured rather than left to
    // whatever the rectangle it ends up drawing into happens to be.
    camera_->setAspect(1.0);

    // The marker carries its OWN light rig: a HUD overlay is drawn in its own scene, whose only other source of light
    // would be the backends' flat ambient fallback - which leaves the arrows as colour silhouettes, with no shading
    // to read a shaft as a cylinder or a tip as a cone. The key light follows the camera (see applyMirror), so the
    // face the camera sees is the lit one from every orbit.
    ambient_   = Light::createAmbient();
    ambient_->setIntensity(kAmbientIntensity);
    key_light_ = Light::createDirectional(vn::math::Vec3d(0.0, 0.0, -1.0));
    key_light_->setIntensity(kKeyIntensity);

    rebuild();
}

AxisGizmo::~AxisGizmo() = default;

sptr<Camera> AxisGizmo::camera() const
{
    return camera_;
}

Viewport AxisGizmo::boxViewport() const
{
    return box_;
}

void AxisGizmo::setAxisLength(double length)
{
    if (length > 0.0 && length != style_.length) {
        style_.length = length;
        rebuild();
    }
}

void AxisGizmo::setThickness(double thickness)
{
    if (thickness > 0.0 && thickness != style_.tip_radius) {
        // An arrow's widest radius is its cone's; the shaft keeps the share a default marker gives it, so a thicker
        // marker stays an arrow rather than becoming a spike on a hairline.
        style_.tip_radius   = thickness;
        style_.shaft_radius = thickness * kAxesShaftToTipRatio;
        rebuild();
    }
}

void AxisGizmo::setStyle(const AxesStyle& style)
{
    if (style != style_) {
        style_ = style;
        rebuild();
    }
}

const AxesStyle& AxisGizmo::axesStyle() const
{
    return style_;
}

void AxisGizmo::setBoxSize(int size)
{
    if (size > 0 && size != size_px_) {
        size_px_ = size;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

void AxisGizmo::setPixelRatio(double ratio)
{
    if (ratio > 0.0 && ratio != pixel_ratio_) {
        pixel_ratio_ = ratio;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

void AxisGizmo::setSourceCamera(const sptr<Camera>& camera)
{
    source_camera_ = camera;
}

sptr<Camera> AxisGizmo::sourceCamera() const
{
    return source_camera_.lock();
}

sptr<Scene> AxisGizmo::content() const
{
    return content_;
}

void AxisGizmo::onSurfaceResized(int width, int height)
{
    surface_w_ = width;
    surface_h_ = height;
    if (surface_w_ <= 0 || surface_h_ <= 0) {
        box_ = Viewport{};
        return;
    }
    // Convert the host's logical surface size into device pixels, which is the space the backend's native
    // surface uses for viewports. The box side and the shared margin are LOGICAL lengths too (the same that
    // ViewCube and FpsOverlay state), converted here once through the pixel ratio.
    const detail::PixelRatio ratio{ pixel_ratio_ };
    const detail::DeviceSize device = detail::toDeviceSize(detail::LogicalSize{ surface_w_, surface_h_ }, ratio);
    if (!device.isValid()) {
        box_ = Viewport{};
        return;
    }
    const int margin_px      = detail::toDeviceLength(detail::kHudMarginPixels, ratio);
    const int requested_side = detail::toDeviceLength(size_px_, ratio);
    // Bottom-left corner in top-left-origin device coordinates.
    //
    // A window mid-layout can be smaller than the box plus its margins in EITHER direction (measured 100x30 on the
    // demo's first shown frame): then the box does not fit and the honest spelling of that is a ZERO-area rectangle,
    // which the backend's empty-rectangle rule skips. The naive `device.height - 2 * margin_px` went NEGATIVE
    // there and announced a -2x-2 viewport - the same skip downstream, but as garbage handed to the backend rather
    // than a stated decision. The width is clamped by the same room because the box is square and anchored to the
    // bottom-left corner: a narrow window must not push its right edge outside the surface.
    const int available_width  = device.width - 2 * margin_px;
    const int available_height = device.height - 2 * margin_px;
    const int fitted           = available_width < available_height ? available_width : available_height;
    const int side             = fitted > 0 ? (requested_side > fitted ? fitted : requested_side) : 0;
    if (side <= 0) {
        box_ = Viewport{};
        return;
    }
    box_ = Viewport{ area_x_ + margin_px, area_y_ + device.height - margin_px - side, side, side };
}

void AxisGizmo::setAreaOrigin(int x, int y)
{
    if (area_x_ == x && area_y_ == y) {
        return;
    }
    area_x_ = x;
    area_y_ = y;
    // Re-lay out inside the new area with the size that is already known, so the overlay is where it belongs
    // on the very next frame rather than on the next resize.
    onSurfaceResized(surface_w_, surface_h_);
}

void AxisGizmo::onFrame(const FrameContext&)
{
    applyMirror();
    // WHAT THIS HOOK WROTE IS WHAT THE FRAME DRAWS: a frame takes the scene's latest publication (see
    // detail::PublicationStore), so an update that moved content posts one - a hook that edited content and stayed
    // silent would leave the frame drawing the previous picture.
    if (content_ != nullptr) {
        (void)content_->publish();
    }
}

void AxisGizmo::applyMirror()
{
    if (const sptr<Camera> source = source_camera_.lock(); source != nullptr) {
        applyCameraMirror(camera_.get(), source.get(), MirrorMode::Orientation);
    }

    const vn::math::Vec3d to_target = camera_->target() - camera_->eye();
    if (to_target.length() > 1.0e-9) {
        const vn::math::Vec3d forward = to_target.normalized();
        vn::math::Vec3d       right   = forward.cross(camera_->up());
        if (right.length2() > 1.0e-18 && marker_ != nullptr) {
            right = right.normalized();
            const vn::math::Vec3d          up = right.cross(forward).normalized();
            const rptr<const AttributeChannel> positions = marker_->buffer(0);
            const std::span<const vn::math::Vec3f> vertices =
                positions != nullptr ? positions->vec3View() : std::span<const vn::math::Vec3f>{};
            if (!vertices.empty()) {
                // Anchor the projected silhouette's left/bottom bounds to the window's left/bottom edges: the
                // marker touches the bottom-left corner of its box at every orientation instead of leaving square
                // framing padding between the visible arrows and the area edges.
                const vn::math::Vec3d eye = camera_->eye();
                double                min_x = std::numeric_limits<double>::infinity();
                double                min_y = std::numeric_limits<double>::infinity();
                for (const vn::math::Vec3f& vertex : vertices) {
                    const vn::math::Vec3d offset(static_cast<double>(vertex.x) - eye.x,
                                                  static_cast<double>(vertex.y) - eye.y,
                                                  static_cast<double>(vertex.z) - eye.z);
                    min_x = std::min(min_x, offset.dot(right));
                    min_y = std::min(min_y, offset.dot(up));
                }
                const double side = 2.0 * frame_half_extent_;
                camera_->setOrthographic(min_x, min_x + side, min_y, min_y + side, kNearPlane, kFarPlane);
            }
        }
        // The key light travels from the eye towards what the framing camera looks at, so the side the camera sees is
        // the lit one at every orbit (a world-fixed light would leave an arrow flat exactly when the view arrives from
        // its far side). The framing camera always looks at the marker's origin - applyCameraMirror() builds it that
        // way.
        if (key_light_ != nullptr) {
            key_light_->setDirection(forward);
        }
    }
}

void AxisGizmo::rebuild()
{
    // ONE geometry, ONE draw: the marker's three arrows share a vertex stream and are told apart by their vertex
    // colour (see makeAxesMarker). What the gizmo adds to that geometry is its camera, its light rig and its box - the
    // arrows' streams are a prototype's, shared with every other marker built from the same style.
    marker_ = makeAxesMarker(style_);
    marker_->setName(u8"axis_gizmo");

    // Fit the framing window to the marker's bounding radius, with a small anti-clipping safety margin. The window is
    // then shifted per frame to touch the marker's projected left/bottom bounds.
    double radius = 0.0;
    if (const rptr<const AttributeChannel> positions = marker_->buffer(0); positions != nullptr) {
        for (const vn::math::Vec3f& vertex : positions->vec3View()) {
            const double x = static_cast<double>(vertex.x);
            const double y = static_cast<double>(vertex.y);
            const double z = static_cast<double>(vertex.z);
            radius         = std::max(radius, std::sqrt(x * x + y * y + z * z));
        }
    }
    frame_half_extent_ = radius > 0.0 ? radius * kFramingSafety : kDefaultHalfExtent;

    auto root = vn::make_shared<Group>();
    root->addChild(marker_);

    auto scene = vn::make_shared<Scene>();
    scene->setRoot(root);
    scene->addLight(ambient_);
    scene->addLight(key_light_);
    content_ = std::move(scene);
    applyMirror();
}

VN_GRAPHICS_NS_END

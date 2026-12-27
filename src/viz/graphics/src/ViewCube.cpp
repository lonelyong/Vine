#include <vine/graphics/ViewCube.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/geom/spatial/Ray.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/models/Array.hpp>
#include <vine/windowing/InputEvent.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/CameraMirror.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Scene.hpp>

#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(ViewCube, Object);

namespace
{

using vn::math::Vec2d;
using vn::math::Vec3d;
using vn::math::Vec3f;

/// Unit-cube half extent in the framing scene.
constexpr double kCubeHalf        = 1.0;
/// Framing distance; chosen so the eye-to-target distance keeps the cube between the parallel planes.
constexpr double kFramingDistance = 4.6;
/// Half extent of the square orthographic window. Strictly larger than the cube's half diagonal sqrt(3) so the
/// cube fits at every orientation, with margin around its largest silhouette.
constexpr double kOrthoHalfExtent = 1.9;
static_assert(kOrthoHalfExtent > kCubeHalf * 1.74, "the parallel window must contain the cube at every orientation");
/// Depth range around the framing distance (the cube spans [kFramingDistance - sqrt(3), kFramingDistance + sqrt(3)]).
constexpr double kNearPlane           = 0.5;
constexpr double kFarPlane            = 12.0;
/// Device-pixel margin around the cube box (the same unit as the box itself, like the axis gizmo).
constexpr int kMarginPixels           = 16;
/// A coordinate at or beyond this fraction of the half extent counts as part of an edge or corner hit band.
constexpr double kFeatureBand         = 0.78;
/// The same band in world units: the drawn 3x3 cell grid and hit classification share one boundary.
constexpr double kFeatureExtent       = kCubeHalf * kFeatureBand;
/// Layering of face overlays above the body surface, in world units (the framing is parallel, so these stay exact).
constexpr double kFaceHighlightOffset = 0.006;
constexpr double kFaceLineOffset      = 0.012;
constexpr double kFaceLabelOffset     = 0.018;
/// Widths of the dark outer frame and internal 3x3 cell lines on a face.
constexpr double kFrameWidth          = 0.05;
constexpr double kGridWidth           = 0.03;
/// Axis-letter stroke dimensions on a face.
constexpr double kGlyphHalfWidth      = 0.26;
constexpr double kGlyphHalfHeight     = 0.34;
constexpr double kGlyphStrokeHalf     = 0.045;

bool isZeroOrSign(const std::int8_t value) noexcept
{
    return value >= -1 && value <= 1;
}

Vec3d faceTangent(const Vec3d& normal) noexcept
{
    const Vec3d helper = std::abs(normal.z) > 0.5 ? Vec3d(1.0, 0.0, 0.0) : Vec3d(0.0, 0.0, 1.0);
    return (helper - normal * helper.dot(normal)).normalized();
}

Vec3d axisDirection(const int axis) noexcept
{
    switch (axis) {
    case 0: return Vec3d(1.0, 0.0, 0.0);
    case 1: return Vec3d(0.0, 1.0, 0.0);
    default: return Vec3d(0.0, 0.0, 1.0);
    }
}

/// One face's coordinate frame: outward normal, in-plane right/up axes and the overlay plane origin.
struct FaceBasis {
    Vec3d normal;
    Vec3d u;
    Vec3d v;
    Vec3d center;
};

FaceBasis faceBasis(const Vec3d& normal, const double offset) noexcept
{
    const Vec3d u = faceTangent(normal);
    const Vec3d v = normal.cross(u);
    return FaceBasis{ normal, u, v, normal * (kCubeHalf + offset) };
}

/// Authoring target for one vertex-coloured triangle mesh.
struct MeshWriter {
    vn::models::Vec3fArray  positions;
    vn::models::Vec3fArray  normals;
    vn::models::UInt32Array indices;
    std::vector<float>      colors;

    void appendQuad(const Vec3d (&corners)[4], const Vec3d& normal, const Colorf& color)
    {
        const std::uint32_t base = static_cast<std::uint32_t>(positions.size());
        for (const Vec3d& corner : corners) {
            positions.push_back(Vec3f(static_cast<float>(corner.x), static_cast<float>(corner.y), static_cast<float>(corner.z)));
            normals.push_back(Vec3f(static_cast<float>(normal.x), static_cast<float>(normal.y), static_cast<float>(normal.z)));
            colors.push_back(color.r);
            colors.push_back(color.g);
            colors.push_back(color.b);
            colors.push_back(color.a);
        }
        indices.push_back(base + 0U);
        indices.push_back(base + 1U);
        indices.push_back(base + 2U);
        indices.push_back(base + 0U);
        indices.push_back(base + 2U);
        indices.push_back(base + 3U);
    }
};

void appendFaceRect(MeshWriter&      mesh,
                    const FaceBasis& basis,
                    const double     center_u,
                    const double     center_v,
                    const double     half_u,
                    const double     half_v,
                    const Colorf&    color)
{
    const Vec3d center     = basis.center + basis.u * center_u + basis.v * center_v;
    const Vec3d corners[4] = { center - basis.u * half_u - basis.v * half_v,
                               center + basis.u * half_u - basis.v * half_v,
                               center + basis.u * half_u + basis.v * half_v,
                               center - basis.u * half_u + basis.v * half_v };
    mesh.appendQuad(corners, basis.normal, color);
}

/// Appends a constant-width stroke between two face coordinates as a flat quad above the face overlays.
void appendFaceStroke(MeshWriter&   mesh,
                      const Vec3d&  normal,
                      const Vec3d&  right,
                      const Vec3d&  up,
                      const double  ax,
                      const double  ay,
                      const double  bx,
                      const double  by,
                      const double  half_width,
                      const Colorf& color)
{
    const Vec3d origin     = normal * (kCubeHalf + kFaceLabelOffset);
    const Vec3d a          = origin + right * ax + up * ay;
    const Vec3d b          = origin + right * bx + up * by;
    const Vec3d direction  = (b - a).normalized();
    const Vec3d side       = normal.cross(direction) * half_width;
    const Vec3d corners[4] = { a - side, b - side, b + side, a + side };
    mesh.appendQuad(corners, normal, color);
}

/// Appends the dark outer frame and 3x3 cell grid on a face. The grid lines sit at the hit band, so the drawn
/// cell boundaries are exactly the clickable face/edge/corner boundaries.
void appendFaceFrameAndGrid(MeshWriter& mesh, const Vec3d& normal, const Colorf& ink)
{
    const FaceBasis basis        = faceBasis(normal, kFaceLineOffset);
    const double    inner        = kCubeHalf - kFrameWidth;
    const double    frame_center = kCubeHalf - kFrameWidth * 0.5;
    appendFaceRect(mesh, basis, 0.0, -frame_center, kCubeHalf, kFrameWidth * 0.5, ink);
    appendFaceRect(mesh, basis, 0.0, frame_center, kCubeHalf, kFrameWidth * 0.5, ink);
    appendFaceRect(mesh, basis, -frame_center, 0.0, kFrameWidth * 0.5, inner, ink);
    appendFaceRect(mesh, basis, frame_center, 0.0, kFrameWidth * 0.5, inner, ink);

    const double line_half = kGridWidth * 0.5;
    appendFaceRect(mesh, basis, -kFeatureExtent, 0.0, line_half, inner, ink);
    appendFaceRect(mesh, basis, kFeatureExtent, 0.0, line_half, inner, ink);
    appendFaceRect(mesh, basis, 0.0, -kFeatureExtent, inner, line_half, ink);
    appendFaceRect(mesh, basis, 0.0, kFeatureExtent, inner, line_half, ink);
}

/// Appends a three-stroke axis letter on a face, upright when the face is looked at from outside.
void appendFaceLabel(MeshWriter& mesh, const Vec3d& normal, const char glyph, const Colorf& ink)
{
    const Vec3d preferred_up = std::abs(normal.z) > 0.5 ? Vec3d(0.0, 1.0, 0.0) : Vec3d(0.0, 0.0, 1.0);
    const Vec3d right        = (-normal).cross(preferred_up).normalized();
    const Vec3d up           = normal.cross(right);
    const auto  stroke       = [&](const double ax, const double ay, const double bx, const double by) {
        appendFaceStroke(mesh, normal, right, up, ax, ay, bx, by, kGlyphStrokeHalf, ink);
    };

    constexpr double w = kGlyphHalfWidth;
    constexpr double h = kGlyphHalfHeight;
    if (glyph == 'X') {
        stroke(-w, -h, w, h);
        stroke(-w, h, w, -h);
    }
    else if (glyph == 'Y') {
        stroke(-w, h, 0.0, 0.0);
        stroke(w, h, 0.0, 0.0);
        stroke(0.0, 0.0, 0.0, -h);
    }
    else {
        stroke(-w, h, w, h);
        stroke(w, h, -w, -h);
        stroke(-w, -h, w, -h);
    }
}

sptr<Geometry> makeGeometry(MeshWriter&& mesh, const sptr<Material>& material)
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(packAttribute(mesh.positions));
    geometry->setNormals(packAttribute(mesh.normals));
    if (!mesh.colors.empty()) {
        geometry->addBuffer(Geometry::kColorLocation, AttributeChannel::packed(std::move(mesh.colors), 4u));
    }
    Primitive draw;
    draw.topology = Topology::Triangles;
    draw.indices  = Primitive::IndexSpan::whole(packIndices(mesh.indices));
    geometry->setPrimitive(0U, std::move(draw));
    geometry->setMaterial(material);
    return geometry;
}

/// Appends one cell block on one face: the center block for a face cell, an edge strip for an edge cell and a
/// corner block for a corner cell. The range along each in-face world axis follows the cell's signs.
void appendCellBlock(MeshWriter& mesh, const FaceBasis& basis, const int face_axis, const ViewCubeCell& cell, const Colorf& color)
{
    const int signs[3] = { cell.x, cell.y, cell.z };
    double    lo[3]    = { 0.0, 0.0, 0.0 };
    double    hi[3]    = { 0.0, 0.0, 0.0 };
    for (int axis = 0; axis < 3; ++axis) {
        if (axis == face_axis) {
            continue;
        }
        if (signs[axis] == 0) {
            lo[axis] = -kFeatureExtent;
            hi[axis] = kFeatureExtent;
        }
        else if (signs[axis] > 0) {
            lo[axis] = kFeatureExtent;
            hi[axis] = kCubeHalf;
        }
        else {
            lo[axis] = -kCubeHalf;
            hi[axis] = -kFeatureExtent;
        }
    }

    // Face normals are axis-aligned, so the face's u and v are signed world axes; map the two world ranges onto them.
    const double u_components[3] = { basis.u.x, basis.u.y, basis.u.z };
    const double v_components[3] = { basis.v.x, basis.v.y, basis.v.z };
    int          u_axis          = 0;
    int          v_axis          = 0;
    double       u_sign          = 1.0;
    double       v_sign          = 1.0;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(u_components[axis]) > 0.5) {
            u_axis = axis;
            u_sign = u_components[axis] > 0.0 ? 1.0 : -1.0;
        }
        if (std::abs(v_components[axis]) > 0.5) {
            v_axis = axis;
            v_sign = v_components[axis] > 0.0 ? 1.0 : -1.0;
        }
    }
    const double center_u = u_sign * (lo[u_axis] + hi[u_axis]) * 0.5;
    const double center_v = v_sign * (lo[v_axis] + hi[v_axis]) * 0.5;
    const double half_u   = (hi[u_axis] - lo[u_axis]) * 0.5;
    const double half_v   = (hi[v_axis] - lo[v_axis]) * 0.5;
    appendFaceRect(mesh, basis, center_u, center_v, half_u, half_v, color);
}

/// Builds one highlight patch: the cell's block on every face it touches (one for a face, two for an edge, three
/// for a corner). Hidden faces are occluded by the cube body's depth, leaving the visible blocks highlighted.
sptr<Geometry> makeHighlightGeometry(const ViewCubeCell& cell, const sptr<Material>& material)
{
    MeshWriter mesh;
    const int  signs[3] = { cell.x, cell.y, cell.z };
    for (int axis = 0; axis < 3; ++axis) {
        if (signs[axis] == 0) {
            continue;
        }
        const Vec3d     normal = axisDirection(axis) * static_cast<double>(signs[axis]);
        const FaceBasis basis  = faceBasis(normal, kFaceHighlightOffset);
        appendCellBlock(mesh, basis, axis, cell, Colorf::kWhite);
    }

    auto geometry = makeGeometry(std::move(mesh), material);
    geometry->setVisible(false);
    return geometry;
}

/// Intersects a ray with the unit cube [-1, 1]^3; returns the nearest non-negative hit distance, if any.
std::optional<double> intersectUnitCube(const vn::geom::spatial::Rayd& ray) noexcept
{
    const Vec3d  origin(ray.origin.x, ray.origin.y, ray.origin.z);
    const Vec3d  direction = ray.direction;
    double       t_min     = -std::numeric_limits<double>::infinity();
    double       t_max     = std::numeric_limits<double>::infinity();
    const double o[3]      = { origin.x, origin.y, origin.z };
    const double d[3]      = { direction.x, direction.y, direction.z };
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1.0e-12) {
            if (o[axis] < -kCubeHalf || o[axis] > kCubeHalf) {
                return std::nullopt;
            }
            continue;
        }
        double t1 = (-kCubeHalf - o[axis]) / d[axis];
        double t2 = (kCubeHalf - o[axis]) / d[axis];
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        t_min = std::max(t_min, t1);
        t_max = std::min(t_max, t2);
        if (t_min > t_max) {
            return std::nullopt;
        }
    }
    if (t_max < 0.0) {
        return std::nullopt;
    }
    return t_min >= 0.0 ? t_min : t_max;
}

} // namespace

bool ViewCubeCell::isValid() const noexcept
{
    return isZeroOrSign(x) && isZeroOrSign(y) && isZeroOrSign(z) && !(x == 0 && y == 0 && z == 0);
}

int ViewCubeCell::featureCount() const noexcept
{
    if (!isValid()) {
        return 0;
    }
    return (x != 0 ? 1 : 0) + (y != 0 ? 1 : 0) + (z != 0 ? 1 : 0);
}

Vec3d ViewCubeCell::direction() const noexcept
{
    if (!isValid()) {
        return Vec3d(0.0, 0.0, 0.0);
    }
    return Vec3d(static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)).normalized();
}

std::array<ViewCubeCell, kViewCubeCellCount> viewCubeCells() noexcept
{
    std::array<ViewCubeCell, kViewCubeCellCount> cells{};
    std::size_t                                  next = 0;
    for (int feature = 1; feature <= 3; ++feature) {
        for (int z = -1; z <= 1; ++z) {
            for (int y = -1; y <= 1; ++y) {
                for (int x = -1; x <= 1; ++x) {
                    const ViewCubeCell cell{ static_cast<std::int8_t>(x), static_cast<std::int8_t>(y), static_cast<std::int8_t>(z) };
                    if (cell.featureCount() == feature) {
                        cells[next++] = cell;
                    }
                }
            }
        }
    }
    return cells;
}

std::optional<ViewOrientation> viewCubeOrientation(const ViewCubeCell cell) noexcept
{
    if (!cell.isValid()) {
        return std::nullopt;
    }
    const Vec3d preferred_up = (cell.x == 0 && cell.y == 0) ? Vec3d(0.0, 1.0, 0.0) : Vec3d(0.0, 0.0, 1.0);
    return ViewOrientation::from(cell.direction(), preferred_up);
}

ViewCube::ViewCube()
{
    camera_ = vn::make_shared<Camera>();
    camera_->lookAt(Vec3d(0.0, 0.0, kFramingDistance), Vec3d(0.0, 0.0, 0.0), Vec3d(0.0, 1.0, 0.0));
    camera_->setOrthographic(-kOrthoHalfExtent, kOrthoHalfExtent, -kOrthoHalfExtent, kOrthoHalfExtent, kNearPlane, kFarPlane);

    ambient_ = Light::createAmbient();
    ambient_->setIntensity(0.55f);
    key_light_ = Light::createDirectional(Vec3d(0.0, 0.0, -1.0));
    key_light_->setIntensity(0.65f);

    rebuild();
    applyHoverVisual();
}

ViewCube::~ViewCube() = default;

void ViewCube::setBoxSize(const int size)
{
    if (size > 0 && size != size_px_) {
        size_px_ = size;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

void ViewCube::setPixelRatio(const double ratio)
{
    if (ratio > 0.0 && ratio != pixel_ratio_) {
        pixel_ratio_ = ratio;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

void ViewCube::setAreaOrigin(const int x, const int y)
{
    if (area_x_ == x && area_y_ == y) {
        return;
    }
    area_x_ = x;
    area_y_ = y;
    onSurfaceResized(surface_w_, surface_h_);
}

void ViewCube::setSourceCamera(const sptr<Camera>& camera)
{
    source_camera_ = camera;
}

sptr<Camera> ViewCube::sourceCamera() const
{
    return source_camera_.lock();
}

sptr<Scene> ViewCube::content() const
{
    return content_;
}

sptr<Camera> ViewCube::camera() const
{
    return camera_;
}

Viewport ViewCube::boxViewport() const
{
    return box_;
}

void ViewCube::onSurfaceResized(const int width, const int height)
{
    surface_w_ = width;
    surface_h_ = height;
    if (surface_w_ <= 0 || surface_h_ <= 0) {
        box_ = Viewport{};
        return;
    }

    const detail::DeviceSize device = detail::toDeviceSize(detail::LogicalSize{ surface_w_, surface_h_ }, detail::PixelRatio{ pixel_ratio_ });
    if (!device.isValid()) {
        box_ = Viewport{};
        return;
    }

    const int available_width  = device.width - 2 * kMarginPixels;
    const int available_height = device.height - 2 * kMarginPixels;
    const int fitted           = std::min(available_width, available_height);
    const int side             = fitted > 0 ? std::min(size_px_, fitted) : 0;
    if (side <= 0) {
        box_ = Viewport{};
        return;
    }
    box_ = Viewport{ area_x_ + device.width - kMarginPixels - side, area_y_ + kMarginPixels, side, side };
}

std::optional<ViewCubeCell> ViewCube::cellAt(const double x, const double y) const
{
    if (!box_.isValid()) {
        return std::nullopt;
    }

    const double device_x = x * pixel_ratio_;
    const double device_y = y * pixel_ratio_;
    if (device_x < static_cast<double>(box_.x) || device_y < static_cast<double>(box_.y)) {
        return std::nullopt;
    }
    if (device_x >= static_cast<double>(box_.x + box_.width) || device_y >= static_cast<double>(box_.y + box_.height)) {
        return std::nullopt;
    }

    const double                  u   = (device_x - static_cast<double>(box_.x)) / static_cast<double>(box_.width);
    const double                  v   = (device_y - static_cast<double>(box_.y)) / static_cast<double>(box_.height);
    const vn::geom::spatial::Rayd ray = camera_->screenToWorldRay(Vec2d(u, v));
    const auto                    hit = intersectUnitCube(ray);
    if (!hit.has_value()) {
        return std::nullopt;
    }

    const double p[3] = { ray.origin.x + ray.direction.x * (*hit), ray.origin.y + ray.direction.y * (*hit), ray.origin.z + ray.direction.z * (*hit) };
    const double a[3] = { std::abs(p[0]), std::abs(p[1]), std::abs(p[2]) };

    // A hit point lies on the cube surface, so at least one coordinate is at +/-1 and every coordinate in the feature
    // band names a face, edge or corner axis; a point below the band on every axis cannot be a valid cell.
    std::int8_t signs[3] = { 0, 0, 0 };
    for (int axis = 0; axis < 3; ++axis) {
        if (a[axis] >= kFeatureExtent) {
            signs[axis] = p[axis] >= 0.0 ? 1 : -1;
        }
    }
    const ViewCubeCell cell{ signs[0], signs[1], signs[2] };
    if (!cell.isValid()) {
        return std::nullopt;
    }
    return cell;
}

std::optional<ViewCubeCell> ViewCube::hoveredCell() const noexcept
{
    return hovered_;
}

void ViewCube::setHoveredCell(std::optional<ViewCubeCell> cell)
{
    if (cell.has_value() && !cell->isValid()) {
        cell.reset();
    }
    if (hovered_ == cell) {
        return;
    }
    hovered_ = cell;
    applyHoverVisual();
    (void)content_->publish();
}

void ViewCube::onFrame(const FrameContext&)
{
    applyMirror();
    // WHAT THIS HOOK WROTE IS WHAT THE FRAME DRAWS: publish the hover highlight or orientation change for the next
    // frame, exactly as the axis gizmo does.
    (void)content_->publish();
}

bool ViewCube::contains(const double x, const double y) const
{
    return cellAt(x, y).has_value();
}

void ViewCube::onAttach(ViewNavigation& navigation)
{
    navigation_ = &navigation;
}

void ViewCube::onDetach()
{
    setHoveredCell(std::nullopt);
    navigation_ = nullptr;
}

Tool::Claim ViewCube::onPress(const vn::windowing::MouseEvent& event)
{
    // The router only calls onPress for a pointer inside contains(); checking the cell again would repeat the ray.
    return event.button == vn::windowing::MouseButton::Left ? Tool::Claim::OnRelease : Tool::Claim::None;
}

void ViewCube::onRelease(const vn::windowing::MouseEvent& event)
{
    if (event.button != vn::windowing::MouseButton::Left) {
        return;
    }
    const std::optional<ViewCubeCell> cell = cellAt(event.x, event.y);
    setHoveredCell(std::nullopt);
    if (!cell.has_value() || navigation_ == nullptr) {
        return;
    }
    const std::optional<ViewOrientation> orientation = viewCubeOrientation(*cell);
    if (orientation.has_value()) {
        (void)navigation_->orientTo(*orientation);
    }
}

void ViewCube::onMove(const vn::windowing::MouseEvent& event)
{
    setHoveredCell(cellAt(event.x, event.y));
}

void ViewCube::onCancel(Tool::CancelReason)
{
    setHoveredCell(std::nullopt);
}

void ViewCube::onHoverLeave()
{
    setHoveredCell(std::nullopt);
}

void ViewCube::applyMirror()
{
    if (const sptr<Camera> source = source_camera_.lock(); source != nullptr) {
        applyCameraMirror(camera_.get(), source.get(), MirrorMode::Orientation);
    }

    // The key light follows the framing camera, so the faces the user sees stay lit from every orbit.
    key_light_->setDirection((camera_->target() - camera_->eye()).normalized());
}

void ViewCube::rebuild()
{
    struct FaceStyle {
        Vec3d  normal;
        Colorf color;
    };

    const FaceStyle faces[6] = {
        { Vec3d(1.0,  0.0,  0.0),  Colorf(0.88f, 0.47f, 0.40f, 1.0f) },
        { Vec3d(-1.0, 0.0,  0.0),  Colorf(0.72f, 0.37f, 0.33f, 1.0f) },
        { Vec3d(0.0,  1.0,  0.0),  Colorf(0.50f, 0.76f, 0.49f, 1.0f) },
        { Vec3d(0.0,  -1.0, 0.0),  Colorf(0.38f, 0.60f, 0.39f, 1.0f) },
        { Vec3d(0.0,  0.0,  1.0),  Colorf(0.46f, 0.66f, 0.92f, 1.0f) },
        { Vec3d(0.0,  0.0,  -1.0), Colorf(0.34f, 0.51f, 0.75f, 1.0f) },
    };
    const Colorf ink(0.08f, 0.09f, 0.12f, 1.0f);

    MeshWriter body_mesh;
    for (const FaceStyle& face : faces) {
        const FaceBasis basis = faceBasis(face.normal, 0.0);
        appendFaceRect(body_mesh, basis, 0.0, 0.0, kCubeHalf, kCubeHalf, face.color);
        appendFaceFrameAndGrid(body_mesh, face.normal, ink);
        const char glyph = std::abs(face.normal.x) > 0.5 ? 'X' : (std::abs(face.normal.y) > 0.5 ? 'Y' : 'Z');
        appendFaceLabel(body_mesh, face.normal, glyph, ink);
    }

    auto body_material = vn::make_shared<Material>();
    body_material->setBaseColor(Colorf::kWhite);
    body_material->setRoughness(1.0f);

    const auto highlight_material = vn::make_shared<Material>();
    highlight_material->setBaseColor(Colorf(1.0f, 0.65f, 0.14f, 1.0f));
    highlight_material->setRoughness(1.0f);

    auto body = makeGeometry(std::move(body_mesh), body_material);
    body->setName(u8"view_cube_body");

    auto root = vn::make_shared<Group>();
    root->setName(u8"view_cube_root");
    root->addChild(body);

    const auto cells = viewCubeCells();
    for (std::size_t index = 0; index < cells.size(); ++index) {
        highlights_[index] = makeHighlightGeometry(cells[index], highlight_material);
        highlights_[index]->setName(u8"view_cube_highlight");
        highlights_[index]->setVisible(false);
        root->addChild(highlights_[index]);
    }

    auto scene = vn::make_shared<Scene>();
    scene->setName(u8"view_cube");
    scene->setRoot(root);
    scene->addLight(ambient_);
    scene->addLight(key_light_);
    content_ = std::move(scene);
}

void ViewCube::applyHoverVisual()
{
    const auto cells = viewCubeCells();
    for (std::size_t index = 0; index < kViewCubeCellCount; ++index) {
        highlights_[index]->setVisible(hovered_.has_value() && cells[index] == *hovered_);
    }
}

VN_GRAPHICS_NS_END

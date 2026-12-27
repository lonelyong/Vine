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

#include "MeshAppend.hpp"
#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(ViewCube, Object);

namespace
{

using vn::math::Vec2d;
using vn::math::Vec3d;
using vn::math::Vec3f;

/// Unit-cube half extent in the framing scene.
constexpr double kCubeHalf               = 1.0;
/// Framing distance; chosen so the unit cube occupies most of the square box without clipping at corners.
constexpr double kFramingDistance        = 4.6;
/// Device-pixel margin around the cube box (the same unit as the box itself, like the axis gizmo).
constexpr int kMarginPixels              = 16;
/// A coordinate at or beyond this fraction of the half extent counts as part of an edge or corner hit band.
constexpr double kFeatureBand            = 0.78;
/// Offset of a face highlight above the body face, avoiding z-fighting.
constexpr double kFaceHighlightOffset    = 0.012;
/// How far an edge/corner highlight box sticks out past the body surface.
constexpr double kFeatureHighlightOutset = 0.09;

bool isZeroOrSign(const std::int8_t value) noexcept
{
    return value >= -1 && value <= 1;
}

Vec3d faceTangent(const Vec3d& normal) noexcept
{
    const Vec3d helper = std::abs(normal.z) > 0.5 ? Vec3d(1.0, 0.0, 0.0) : Vec3d(0.0, 0.0, 1.0);
    return (helper - normal * helper.dot(normal)).normalized();
}

void appendFace(vn::models::Vec3fArray&  positions,
                vn::models::Vec3fArray&  normals,
                vn::models::UInt32Array& indices,
                std::vector<float>&      colors,
                const Vec3d&             normal,
                double                   half_extent,
                const Vec3d&             center,
                const Colorf&            color)
{
    const Vec3d         u          = faceTangent(normal);
    const Vec3d         v          = normal.cross(u);
    const Vec3d         corners[4] = { center - u * half_extent - v * half_extent,
                                       center + u * half_extent - v * half_extent,
                                       center + u * half_extent + v * half_extent,
                                       center - u * half_extent + v * half_extent };
    const std::uint32_t base       = static_cast<std::uint32_t>(positions.size());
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

void appendLabelCell(vn::models::Vec3fArray&  positions,
                     vn::models::Vec3fArray&  normals,
                     vn::models::UInt32Array& indices,
                     std::vector<float>&      colors,
                     const Vec3d&             center,
                     const Vec3d&             right,
                     const Vec3d&             up,
                     const Vec3d&             normal,
                     double                   half,
                     const Colorf&            color)
{
    const Vec3d         corners[4] = { center - right * half - up * half,
                                       center + right * half - up * half,
                                       center + right * half + up * half,
                                       center - right * half + up * half };
    const std::uint32_t base       = static_cast<std::uint32_t>(positions.size());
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

/// Appends a small 3x5 block glyph on a cube face, upright when the face is looked at from outside.
void appendFaceLabel(vn::models::Vec3fArray&  positions,
                     vn::models::Vec3fArray&  normals,
                     vn::models::UInt32Array& indices,
                     std::vector<float>&      colors,
                     const Vec3d&             normal,
                     char                     glyph)
{
    static constexpr const char* kGlyphX[5] = { "101", "101", "010", "101", "101" };
    static constexpr const char* kGlyphY[5] = { "101", "101", "010", "010", "010" };
    static constexpr const char* kGlyphZ[5] = { "111", "001", "010", "100", "111" };
    const char* const*           rows       = glyph == 'X' ? kGlyphX : (glyph == 'Y' ? kGlyphY : kGlyphZ);

    const Vec3d      preferred_up = std::abs(normal.z) > 0.5 ? Vec3d(0.0, 1.0, 0.0) : Vec3d(0.0, 0.0, 1.0);
    const Vec3d      right        = (-normal).cross(preferred_up).normalized();
    const Vec3d      up           = normal.cross(right);
    const Vec3d      face_center  = normal * (kCubeHalf + 0.004);
    constexpr double pitch        = 0.135;
    constexpr double half         = 0.060;
    const Colorf     ink(0.95f, 0.95f, 0.95f, 1.0f);

    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 3; ++col) {
            if (rows[row][col] != '1') {
                continue;
            }
            const Vec3d cell_center = face_center + right * (static_cast<double>(col - 1) * pitch) + up * (static_cast<double>(2 - row) * pitch);
            appendLabelCell(positions, normals, indices, colors, cell_center, right, up, normal, half, ink);
        }
    }
}

sptr<Geometry> makeGeometry(vn::models::Vec3fArray positions, vn::models::Vec3fArray normals, vn::models::UInt32Array indices, const sptr<Material>& material)
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(packAttribute(positions));
    geometry->setNormals(packAttribute(normals));
    Primitive draw;
    draw.topology = Topology::Triangles;
    draw.indices  = Primitive::IndexSpan::whole(packIndices(indices));
    geometry->setPrimitive(0U, std::move(draw));
    geometry->setMaterial(material);
    return geometry;
}

/// Builds one highlight patch: a face quad, an edge bar or a corner box slightly outside the unit cube.
sptr<Geometry> makeHighlightGeometry(const ViewCubeCell& cell, const sptr<Material>& material)
{
    vn::models::Vec3fArray  positions;
    vn::models::Vec3fArray  normals;
    vn::models::UInt32Array indices;

    const int count = cell.featureCount();
    if (count == 1) {
        std::vector<float> colors;
        const Vec3d        normal = cell.direction();
        appendFace(positions, normals, indices, colors, normal, kCubeHalf * 0.88, normal * (kCubeHalf + kFaceHighlightOffset), Colorf::kWhite);
    }
    else {
        Vec3f             mn;
        Vec3f             mx;
        const std::int8_t signs[3] = { cell.x, cell.y, cell.z };
        for (int axis = 0; axis < 3; ++axis) {
            const std::int8_t sign = signs[axis];
            float&            lo   = (axis == 0 ? mn.x : (axis == 1 ? mn.y : mn.z));
            float&            hi   = (axis == 0 ? mx.x : (axis == 1 ? mx.y : mx.z));
            if (sign == 0) {
                lo = static_cast<float>(-kCubeHalf * 0.78);
                hi = static_cast<float>(kCubeHalf * 0.78);
            }
            else if (sign > 0) {
                lo = static_cast<float>(kCubeHalf - 0.02);
                hi = static_cast<float>(kCubeHalf + kFeatureHighlightOutset);
            }
            else {
                lo = static_cast<float>(-kCubeHalf - kFeatureHighlightOutset);
                hi = static_cast<float>(-kCubeHalf + 0.02);
            }
        }
        detail::appendBox(positions, normals, indices, mn, mx);
    }

    auto geometry = makeGeometry(std::move(positions), std::move(normals), std::move(indices), material);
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
    camera_->setPerspective(45.0, 0.05, 20.0);
    camera_->setAspect(1.0);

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
    if (!box_.isValid() || camera_ == nullptr || !(pixel_ratio_ > 0.0)) {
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
        if (a[axis] >= kFeatureBand) {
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
    if (content_ != nullptr) {
        (void)content_->publish();
    }
}

void ViewCube::onFrame(const FrameContext&)
{
    applyMirror();
    // WHAT THIS HOOK WROTE IS WHAT THE FRAME DRAWS: publish the hover highlight or orientation change for the next
    // frame, exactly as the axis gizmo does.
    if (content_ != nullptr) {
        (void)content_->publish();
    }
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
    if (event.button != vn::windowing::MouseButton::Left) {
        return Tool::Claim::None;
    }
    return cellAt(event.x, event.y).has_value() ? Tool::Claim::OnRelease : Tool::Claim::None;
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
    if (key_light_ != nullptr && camera_ != nullptr) {
        const Vec3d forward = camera_->target() - camera_->eye();
        if (forward.length() > 1.0e-9) {
            key_light_->setDirection(forward.normalized());
        }
    }
}

void ViewCube::rebuild()
{
    vn::models::Vec3fArray  positions;
    vn::models::Vec3fArray  normals;
    vn::models::UInt32Array indices;
    std::vector<float>      colors;

    struct FaceStyle {
        Vec3d  normal;
        Colorf color;
    };

    const FaceStyle faces[6] = {
        { Vec3d(1.0,  0.0,  0.0),  Colorf(0.78f, 0.32f, 0.28f, 1.0f) },
        { Vec3d(-1.0, 0.0,  0.0),  Colorf(0.45f, 0.24f, 0.24f, 1.0f) },
        { Vec3d(0.0,  1.0,  0.0),  Colorf(0.36f, 0.67f, 0.34f, 1.0f) },
        { Vec3d(0.0,  -1.0, 0.0),  Colorf(0.25f, 0.42f, 0.27f, 1.0f) },
        { Vec3d(0.0,  0.0,  1.0),  Colorf(0.33f, 0.48f, 0.86f, 1.0f) },
        { Vec3d(0.0,  0.0,  -1.0), Colorf(0.22f, 0.30f, 0.55f, 1.0f) },
    };
    for (const FaceStyle& face : faces) {
        appendFace(positions, normals, indices, colors, face.normal, kCubeHalf, face.normal * kCubeHalf, face.color);
        const char glyph = std::abs(face.normal.x) > 0.5 ? 'X' : (std::abs(face.normal.y) > 0.5 ? 'Y' : 'Z');
        appendFaceLabel(positions, normals, indices, colors, face.normal, glyph);
    }

    auto body_material = vn::make_shared<Material>();
    body_material->setBaseColor(Colorf::kWhite);
    body_material->setRoughness(1.0f);

    const auto highlight_material = vn::make_shared<Material>();
    highlight_material->setBaseColor(Colorf(1.0f, 0.72f, 0.16f, 1.0f));
    highlight_material->setRoughness(1.0f);

    body_ = makeGeometry(std::move(positions), std::move(normals), std::move(indices), body_material);
    body_->setName(u8"view_cube_body");

    auto root = vn::make_shared<Group>();
    root->setName(u8"view_cube_root");
    root->addChild(body_);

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
    for (std::size_t index = 0; index < highlights_.size() && index < cells.size(); ++index) {
        if (highlights_[index] == nullptr) {
            continue;
        }
        highlights_[index]->setVisible(hovered_.has_value() && cells[index] == *hovered_);
    }
}

VN_GRAPHICS_NS_END

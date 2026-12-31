#include <vine/graphics/FpsOverlay.hpp>

#include <cstdint>
#include <utility>

#include <vine/Colorf.hpp>
#include <vine/models/Array.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/Scene.hpp>

#include "MeshAppend.hpp"
#include "PixelGeometry.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(FpsOverlay, Object);

namespace
{

/** @brief One seven-segment bar: centre offset and half extents in-plane. */
struct BarSpec {
    double dx, dy, hx, hy;
};

/// Three digits, seven segments each: the row's bars, in the order the pattern bits use.
constexpr std::size_t kSegmentCount   = 3u * 7u;
/// Vertices one bar contributes (six flat faces of four corners).
constexpr std::size_t kVerticesPerBar = 24u;
/// Indices one bar contributes (six quads = twelve triangles).
constexpr std::size_t kIndicesPerBar  = 36u;

/// The colour a lit bar shows. Ambient-only lighting makes the material's diffuse the colour that
/// reaches the frame, so this IS the readout's on-screen colour: a BRIGHT near-white green, because the
/// readout is drawn over whatever the scene shows -- a dim or saturated green gets lost against a bright
/// sky or a mid-tone surface.
constexpr Colorf kLit{ 0.70f, 1.00f, 0.75f, 1.0f };

/// Seven-segment cell proportions in the z == 0 plane (the row is rebuilt from these; the framing derives from them).
constexpr double kCellW       = 0.60;
constexpr double kCellH       = 1.00;
constexpr double kBarT        = 0.12;
constexpr double kBarD        = 0.06;
constexpr double kGap         = 0.14;
constexpr double kRowWidth    = 3.0 * kCellW + 2.0 * kGap;
constexpr double kRowHeight   = kCellH;
/// Half height of the tight orthographic framing window: the digit row plus a small anti-clipping safety margin.
constexpr double kFramingHalfHeight = kRowHeight * 0.5 * 1.01;
/// Orthographic framing depth range around the readout plane.
constexpr double kNearPlane = 0.05;
constexpr double kFarPlane  = 20.0;

} // namespace

FpsOverlay::FpsOverlay()
{
    // Framing camera: the digit row lies in the z == 0 plane; the framing window is set per layout (see frameRow)
    // so the row touches the bottom-right edges of its box and the shared HUD margin is the visible gap to the
    // area corner. The shape of the picture belongs to THIS camera (see Camera), so it is pushed with the window.
    camera_ = vn::make_shared<Camera>();
    camera_->lookAt(vn::math::Vec3d(0.0, 0.0, 1.6), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    frameRow(static_cast<double>(box_width_px_) / static_cast<double>(box_height_px_));
    rebuild();
}

FpsOverlay::~FpsOverlay() = default;

sptr<Camera> FpsOverlay::camera() const
{
    return camera_;
}

Viewport FpsOverlay::boxViewport() const
{
    return box_;
}

void FpsOverlay::setPixelRatio(double ratio)
{
    if (ratio > 0.0 && ratio != pixel_ratio_) {
        pixel_ratio_ = ratio;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

void FpsOverlay::setSize(int width, int height)
{
    if (width > 0 && height > 0 && (width != box_width_px_ || height != box_height_px_)) {
        box_width_px_  = width;
        box_height_px_ = height;
        onSurfaceResized(surface_w_, surface_h_);
    }
}

sptr<Scene> FpsOverlay::content() const
{
    return content_;
}

FpsOverlay::RateWindow& FpsOverlay::rateWindow() noexcept
{
    return rate_window_;
}

const FpsOverlay::RateWindow& FpsOverlay::rateWindow() const noexcept
{
    return rate_window_;
}

bool FpsOverlay::RateWindow::addFrame(double dt_seconds) noexcept
{
    if (!(dt_seconds > 0.0)) {
        return false; // a clock that did not move is not a frame, and feeding it would only add time
    }
    ++frames_;
    elapsed_seconds_ += dt_seconds;
    if (elapsed_seconds_ < window_seconds) {
        return false;
    }

    // frames / elapsed IS what the window averaged, and this is what gets published: no 1/dt of one frame
    // in it, no blending that would print a value no interval ever had (see the class note).
    published_       = static_cast<double>(frames_) / elapsed_seconds_;
    frames_          = 0;
    elapsed_seconds_ = 0.0;
    return true;
}

double FpsOverlay::RateWindow::fps() const noexcept
{
    return published_;
}

void FpsOverlay::onSurfaceResized(int width, int height)
{
    surface_w_ = width;
    surface_h_ = height;
    if (surface_w_ <= 0 || surface_h_ <= 0) {
        box_ = Viewport{};
        return;
    }
    // Convert the host's logical surface size into device pixels, the space the backend's native surface
    // uses for viewports. The box size and the shared HUD margin are logical lengths too, converted once
    // through the same ratio.
    const detail::PixelRatio ratio{ pixel_ratio_ };
    const detail::DeviceSize device = detail::toDeviceSize(detail::LogicalSize{ surface_w_, surface_h_ }, ratio);
    if (!device.isValid()) {
        box_ = Viewport{};
        return;
    }
    const int margin_px = detail::toDeviceLength(detail::kHudMarginPixels, ratio);

    // Fit the readout box into the surface (minus the margin), preserving its aspect so the digits are never
    // stretched or clipped. A surface that cannot hold the margins at all is a zero-area box: keeping the previous
    // rectangle would leave a stale viewport on screen after the area shrank.
    const int available_width  = device.width - 2 * margin_px;
    const int available_height = device.height - 2 * margin_px;
    if (available_width <= 0 || available_height <= 0) {
        box_ = Viewport{};
        return;
    }
    int w = detail::toDeviceLength(box_width_px_, ratio);
    int h = detail::toDeviceLength(box_height_px_, ratio);
    if (w > available_width) {
        const double scale = static_cast<double>(available_width) / w;
        w                  = static_cast<int>(w * scale);
        h                  = static_cast<int>(h * scale);
    }
    if (h > available_height) {
        const double scale = static_cast<double>(available_height) / h;
        w                  = static_cast<int>(w * scale);
        h                  = static_cast<int>(h * scale);
    }
    if (w <= 0 || h <= 0) {
        box_ = Viewport{};
        return;
    }

    // Bottom-right corner of this overlay's area, in top-left-origin device coordinates.
    box_ = Viewport{ area_x_ + device.width - margin_px - w, area_y_ + device.height - margin_px - h, w, h };
    // The box above IS the picture's shape, and the projection is built from the camera's (see Camera) - so the
    // camera is given it here, where the box was last decided. The readout is content laid out for its own box,
    // not a scene culled against a frustum, so this changes nothing about what it holds - only that the row is
    // projected for the rectangle it actually draws into.
    frameRow(static_cast<double>(w) / static_cast<double>(h));
}

void FpsOverlay::frameRow(const double aspect)
{
    camera_->setAspect(aspect);
    const double half_height = kFramingHalfHeight;
    const double half_width  = half_height * aspect;
    const double right       = kRowWidth * 0.5;
    const double bottom      = -kRowHeight * 0.5;
    camera_->setOrthographic(right - 2.0 * half_width, right, bottom, bottom + 2.0 * half_height, kNearPlane, kFarPlane);
}

void FpsOverlay::setAreaOrigin(int x, int y)
{
    if (area_x_ == x && area_y_ == y) {
        return;
    }
    area_x_ = x;
    area_y_ = y;
    // Re-lay out inside the new area with the size that is already known, so the readout is where it belongs
    // on the very next frame rather than on the next resize.
    onSurfaceResized(surface_w_, surface_h_);
}

void FpsOverlay::onFrame(const FrameContext& context)
{
    // The readout's edits land as ONE publication at the end of this hook: the frame takes the scene's latest
    // publication (see detail::PublicationStore), so a hook that wrote content has to post it (see AxisGizmo::onFrame).

    // The interval is the ENGINE's, measured once per frame (see FrameContext): this overlay used to read the clock
    // itself, which meant two overlays could window the same frame differently. 0 is the first frame - nothing was
    // measured yet, and a rate cannot be derived from one sample.
    if (context.elapsed_seconds > 0.0) {
        updateReadout(context.elapsed_seconds);
    }
    if (content_ != nullptr) {
        (void)content_->publish();
    }
}

void FpsOverlay::updateReadout(double dt)
{
    // The window IS the readout's cadence (see RateWindow): a figure is published when one closes, and on a
    // value that does not change nothing happens at all - a change rewrites ONE geometry's positions and
    // announces it (see writePattern), so a steady frame rate costs no data work.
    if (!rate_window_.addFrame(dt)) {
        return;
    }

    int value = static_cast<int>(rate_window_.fps() + 0.5);
    if (value > 999) {
        value = 999;
    }
    if (value == shown_value_) {
        return;
    }
    shown_value_ = value;

    // abcdefg bitmaps, bit 0 = a.
    static const std::uint8_t kDigitSegments[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    const int                 digit_values[3]    = { (value / 100) % 10, (value / 10) % 10, value % 10 };
    std::uint32_t             pattern            = 0u;
    for (int d = 0; d < 3; ++d) {
        pattern |= static_cast<std::uint32_t>(kDigitSegments[digit_values[d]]) << (d * 7);
    }
    writePattern(pattern);
}

void FpsOverlay::writePattern(std::uint32_t pattern)
{
    if (readout_ == nullptr || row_positions_.empty()) {
        return;
    }
    // AN OFF BAR IS COLLAPSED ONTO ITS FIRST CORNER, not left where it is: a box whose corners all
    // coincide covers no pixels, so a segment the digit does not light is not drawn at all. That is the
    // picture the per-segment visibility gate used to produce (no dark "8" behind the number), reached
    // this way because the row is ONE geometry: what a segment can do individually is contribute its
    // vertices, and the honest way to contribute nothing is to contribute no area.
    std::vector<vn::math::Vec3f> positions = row_positions_;
    for (std::size_t seg = 0; seg < kSegmentCount; ++seg) {
        if ((pattern & (1u << seg)) != 0u) {
            continue;
        }
        const std::size_t     base      = seg * kVerticesPerBar;
        const vn::math::Vec3f collapsed = positions[base];
        for (std::size_t v = 0; v < kVerticesPerBar; ++v) {
            positions[base + v] = collapsed;
        }
    }

    // The vertex count is unchanged; what changes is WHERE the positions live (a fresh buffer every update).
    // Two facts travel together and they are different announcements: the new buffer is a new stream by
    // IDENTITY (nothing to say about it - a stream nobody has uploaded yet is simply uploaded), and the
    // geometry's channel set now names that buffer, which is a SHAPE change setPositions() announces itself
    // (it bumps revision()). Bytes are announced on the buffer, and this path never edits one in place, so it
    // has none to announce.
    readout_->setPositions(packAttribute(positions));
    // Nothing is drawn while the row is hidden, and the first measurement is what un-hides it (the row
    // starts blank rather than showing a dark three-eights behind the number).
    readout_->setVisible(true);
}

void FpsOverlay::rebuild()
{
    using vn::math::Vec3f;

    // Seven-segment geometry in the z == 0 plane. Order: a b c d e f g =
    // top, upper-right, lower-right, bottom, lower-left, upper-left, middle.
    static const BarSpec kSegments[7] = {
        { kCellW / 2.0, kCellH,        (kCellW - kBarT) / 2.0, kBarT / 2.0                  }, // a
        { kCellW,       kCellH * 0.75, kBarT / 2.0,            (kCellH / 2.0 - kBarT) / 2.0 }, // b
        { kCellW,       kCellH * 0.25, kBarT / 2.0,            (kCellH / 2.0 - kBarT) / 2.0 }, // c
        { kCellW / 2.0, 0.0,           (kCellW - kBarT) / 2.0, kBarT / 2.0                  }, // d
        { 0.0,          kCellH * 0.25, kBarT / 2.0,            (kCellH / 2.0 - kBarT) / 2.0 }, // e
        { 0.0,          kCellH * 0.75, kBarT / 2.0,            (kCellH / 2.0 - kBarT) / 2.0 }, // f
        { kCellW / 2.0, kCellH / 2.0,  (kCellW - kBarT) / 2.0, kBarT / 2.0                  }, // g
    };
    // Centre the 3-digit row on the origin (kRowWidth / kRowHeight are the framing's own row bounds).
    const double x0 = -kRowWidth / 2.0;
    const double y0 = -kCellH / 2.0;

    // The row is built with EVERY segment lit: this is the template writePattern() copies its lit bars
    // from, and it is what fixes the geometry's vertex and index count for the rest of its life -- what a
    // change edits is which of those bars carry area, never how many vertices exist.
    vn::models::Vec3fArray  positions;
    vn::models::Vec3fArray  normals;
    vn::models::UInt32Array indices;
    positions.reserve(kSegmentCount * kVerticesPerBar);
    normals.reserve(kSegmentCount * kVerticesPerBar);
    indices.reserve(kSegmentCount * kIndicesPerBar);

    for (int d = 0; d < 3; ++d) {
        const double ox = x0 + static_cast<double>(d) * (kCellW + kGap);
        for (int s = 0; s < 7; ++s) {
            const auto& bar = kSegments[s];
            const Vec3f centre(static_cast<float>(ox + bar.dx), static_cast<float>(y0 + bar.dy), 0.0f);
            const Vec3f half(static_cast<float>(bar.hx), static_cast<float>(bar.hy), static_cast<float>(kBarD / 2.0));
            detail::appendBox(positions, normals, indices, centre - half, centre + half);
        }
    }

    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(packAttribute(positions));
    geometry->setNormals(packAttribute(normals));

    // ONE material for the whole row: the bar colour lives here, not per segment, because the row is one
    // draw -- an off segment is expressed by GEOMETRY (no area), never by a colour.
    auto material = vn::make_shared<Material>();
    // On-top HUD content is lit by a pure ambient light, so base_colour * ambient is the bar colour and
    // this IS the readout's on-screen colour whatever the view direction; no highlight is evaluated at all.
    material->setBaseColor(kLit);

    Primitive readout_draw;
    readout_draw.topology = Topology::Triangles;
    readout_draw.indices  = Primitive::IndexSpan::whole(packIndices(indices));
    readout_draw.material = material;
    geometry->setPrimitive(0U, std::move(readout_draw));
    // Hidden until the first measurement: the readout draws the digits' LIT segments only (see
    // writePattern), so it starts blank rather than showing a dark three-eights behind the number.
    geometry->setVisible(false);

    auto root = vn::make_shared<Group>();
    root->addChild(geometry);
    auto scene = vn::make_shared<Scene>();
    scene->setRoot(root);
    content_ = std::move(scene);

    readout_       = geometry;
    row_positions_ = std::move(positions);
    shown_value_   = -1;
}

VN_GRAPHICS_NS_END

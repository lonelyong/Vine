#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>

#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FrameUpdate.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/PassStage.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/Topology.hpp>
#include <vine/graphics/Viewport.hpp>

#include "MeshRegionTypes.hpp"

namespace meshstudio
{

/// Role and pass name of the product's region-selection HUD overlay row.
inline constexpr const char8_t kRegionOverlayRole[] = u8"meshstudio.region_overlay";

/// Stacking order of the region overlay: the top of the HUD stage, above the built-in gizmo/view-cube/readout
/// rows and below the Preview stage.
inline constexpr int kRegionOverlayOrder = vn::graphics::passStageOrder(vn::graphics::PassStage::Preview) - 1;

/**
 * @brief Display-only HUD content for the running box-selection gesture.
 *
 * @details
 * - The object owns its content scene, framing camera and outline geometry; the view owns the object and registers
 *   it as a leaf `PassStage::Overlay` row on the live chain through `PassChain::addOverlay()`.
 * - It receives only `MeshBoxPreview` values: `setPreview()` draws the normalized rectangle in logical surface
 *   pixels with a solid border for `Enclosed` and dashes for `Crossing`, tinted by the selection mode; `clearPreview()`
 *   removes the outline. Idle state has no geometry, so the declared pass costs nothing and never needs a pass commit
 *   per gesture.
 * - The overlay never queries the scene and never feeds the resolver or selection state; its camera maps logical
 *   pixels to normalized device coordinates while the pass viewport maps them to device pixels once per surface
 *   layout.
 * - A frame draws the content scene's publication and never its live tree: the overlay is a `FrameUpdate` beside
 *   `Object` and `onFrame()` posts that publication, exactly as the built-in HUD overlays do (`AxisGizmo`,
 *   `FpsOverlay`, `ViewCube`). The chain runs it once per frame before the frame is built, so the outline the last
 *   preview edit wrote is the picture the next frame draws; a frame with no edit answers `Unchanged`.
 */
class MeshRegionOverlay final : public vn::Object, public vn::graphics::FrameUpdate {
    VN_OBJECT_META(MeshRegionOverlay, vn::Object)

  public:
    /// Logical border width.
    inline static constexpr double kBorderWidth = 1.5;
    /// Logical dash length for a `Crossing` rectangle.
    inline static constexpr double kDashLength = 8.0;
    /// Logical gap length between dashes.
    inline static constexpr double kDashGap = 6.0;

  public:
    MeshRegionOverlay();

  public:
    /// @return The content scene the overlay pass draws (owned here and shared with the pass declaration).
    vn::sptr<vn::graphics::Scene> content() const
    {
        return content_;
    }

    /// @return The framing camera the overlay pass uses (owned here and shared with the pass declaration).
    vn::sptr<vn::graphics::Camera> camera() const
    {
        return camera_;
    }

    /// @return The full-surface device-pixel viewport the overlay pass draws into.
    vn::graphics::Viewport viewport() const noexcept
    {
        return viewport_;
    }

    /// @return The outline geometry, hidden and empty while no preview is shown.
    const vn::sptr<vn::graphics::Geometry>& outline() const noexcept
    {
        return outline_;
    }

    /// @return The preview currently displayed, or an empty value when idle.
    const std::optional<MeshBoxPreview>& preview() const noexcept
    {
        return preview_;
    }

    /// @return Whether a preview is currently displayed.
    bool hasPreview() const noexcept
    {
        return preview_.has_value();
    }

    /**
     * @brief Re-lays out the overlay for a logical surface size and device pixel ratio.
     *
     * @details
     * - The camera frames logical pixels and the pass viewport is the one logical-to-device conversion for the whole
     *   surface; callers pass the values supplied to the chain's layout callback.
     *
     * @param width        Surface width in logical pixels.
     * @param height       Surface height in logical pixels.
     * @param pixel_ratio  Device pixels per logical pixel.
     */
    void onSurfaceResized(int width, int height, double pixel_ratio);

    /**
     * @brief Shows @p preview as the rectangle outline.
     *
     * @param preview Normalized rectangle, rule and selection mode in logical event pixels.
     */
    void setPreview(const MeshBoxPreview& preview);

    /// Hides and clears the outline; no pixels remain and the pass stays declared.
    void clearPreview();

    /**
     * @brief Posts the content scene's publication for the frame about to be built.
     *
     * @details
     * - A frame draws a scene's publication and never its live tree, so the outline `setPreview()`/`clearPreview()`
     *   write reaches the picture through this hook: the chain's `update()` runs it once per frame before the frame
     *   is compiled, as for the built-in HUD overlays. The publication is cheap when nothing changed (`Unchanged`).
     *
     * @param context This frame's context; the overlay posts its content and reads none of its fields.
     */
    void onFrame(const vn::graphics::FrameContext& context) override;

  private:
    /// Rebuilds the outline geometry for @p preview in logical surface coordinates.
    void rebuildOutline(const MeshBoxPreview& preview);

    /// Hides the outline and drops its vertex/index buffers while keeping the pass declared.
    void clearOutlineGeometry();

    /// Appends one border segment quad.
    static void appendSegment(std::vector<vn::math::Vec3f>& positions, std::vector<vn::math::Vec3f>& normals,
                              std::vector<std::uint32_t>& indices, const vn::math::Point3f& a, const vn::math::Point3f& b);

    /// Appends a solid or dashed side from @p a to @p b.
    static void appendSide(std::vector<vn::math::Vec3f>& positions, std::vector<vn::math::Vec3f>& normals,
                           std::vector<std::uint32_t>& indices, const vn::math::Point3f& a, const vn::math::Point3f& b,
                           bool dashed);

    /// @return The outline tint for @p mode.
    static vn::Colorf tintForMode(SelectionMode mode) noexcept;

  private:
    vn::sptr<vn::graphics::Scene>    content_;
    vn::sptr<vn::graphics::Camera>   camera_;
    vn::sptr<vn::graphics::Geometry> outline_;
    vn::sptr<vn::graphics::Material> material_;
    vn::graphics::Viewport        viewport_{};
    std::optional<MeshBoxPreview> preview_{};
};

inline MeshRegionOverlay::MeshRegionOverlay()
{
    camera_ = vn::make_shared<vn::graphics::Camera>();
    // World x/y map directly to logical surface pixels; the mirrored bottom/top makes logical y grow downward like
    // the event coordinates and the backend viewport.
    camera_->lookAt(vn::math::Vec3d(0.0, 0.0, 1.0), vn::math::Vec3d(0.0, 0.0, 0.0), vn::math::Vec3d(0.0, 1.0, 0.0));
    camera_->setOrthographic(0.0, 1.0, 1.0, 0.0, 0.1, 10.0);
    camera_->setAspect(1.0);

    outline_ = vn::make_shared<vn::graphics::Geometry>();
    outline_->setName(u8"meshstudio_region_overlay");
    material_ = vn::make_shared<vn::graphics::Material>();
    material_->setBaseColor(tintForMode(SelectionMode::Replace));
    material_->setMetallic(0.0F);
    material_->setRoughness(1.0F);
    outline_->setMaterial(vn::graphics::MaterialBinding(material_));
    outline_->setVisible(false);

    auto root = vn::make_shared<vn::graphics::Group>();
    root->addChild(outline_);
    content_ = vn::make_shared<vn::graphics::Scene>();
    content_->setRoot(root);

    auto ambient = vn::graphics::Light::createAmbient();
    ambient->setIntensity(1.0F);
    content_->addLight(std::move(ambient));
}

inline void MeshRegionOverlay::onFrame(const vn::graphics::FrameContext&)
{
    // The frame draws the publication, not the live outline: this hook is where a preview edit becomes the picture.
    (void)content_->publish();
}

inline void MeshRegionOverlay::onSurfaceResized(const int width, const int height, const double pixel_ratio)
{
    if (width <= 0 || height <= 0) {
        viewport_ = vn::graphics::Viewport{};
        return;
    }
    const double ratio = pixel_ratio > 0.0 ? pixel_ratio : 1.0;
    viewport_ = vn::graphics::Viewport{ 0, 0, static_cast<int>(static_cast<double>(width) * ratio),
                                        static_cast<int>(static_cast<double>(height) * ratio) };
    camera_->setAspect(static_cast<double>(width) / static_cast<double>(height));
    camera_->setOrthographic(0.0, static_cast<double>(width), static_cast<double>(height), 0.0, 0.1, 10.0);
}

inline vn::Colorf MeshRegionOverlay::tintForMode(const SelectionMode mode) noexcept
{
    switch (mode) {
    case SelectionMode::Replace:
    case SelectionMode::Add:
        return vn::Colorf(0.20F, 0.62F, 1.00F, 1.0F);
    case SelectionMode::Toggle:
        return vn::Colorf(1.00F, 0.76F, 0.18F, 1.0F);
    case SelectionMode::Remove:
        return vn::Colorf(1.00F, 0.30F, 0.24F, 1.0F);
    }
    return vn::Colorf(0.20F, 0.62F, 1.00F, 1.0F);
}

inline void MeshRegionOverlay::setPreview(const MeshBoxPreview& preview)
{
    if (preview_ == preview) {
        return;
    }
    if (preview.rect.xmin == preview.rect.xmax && preview.rect.ymin == preview.rect.ymax) {
        clearPreview();
        return;
    }
    preview_ = preview;
    rebuildOutline(preview);
}

inline void MeshRegionOverlay::clearPreview()
{
    if (!preview_.has_value() && !outline_->isVisible()) {
        return;
    }
    preview_.reset();
    clearOutlineGeometry();
}

inline void MeshRegionOverlay::clearOutlineGeometry()
{
    outline_->setVisible(false);
    outline_->clearPrimitives();
    outline_->setPositions(nullptr);
    outline_->setNormals(nullptr);
}

inline void MeshRegionOverlay::appendSegment(std::vector<vn::math::Vec3f>& positions,
                                            std::vector<vn::math::Vec3f>& normals,
                                            std::vector<std::uint32_t>& indices, const vn::math::Point3f& a,
                                            const vn::math::Point3f& b)
{
    const vn::math::Vec3f direction(b.x - a.x, b.y - a.y, 0.0F);
    const float           length = direction.length();
    if (!(length > 1.0e-6F)) {
        return;
    }
    const vn::math::Vec3f tangent(direction.x / length, direction.y / length, 0.0F);
    const vn::math::Vec3f normal(-tangent.y, tangent.x, 0.0F);
    const auto            half = static_cast<float>(kBorderWidth * 0.5);
    const vn::math::Vec3f offset(normal.x * half, normal.y * half, 0.0F);
    const std::uint32_t   base = static_cast<std::uint32_t>(positions.size());
    const vn::math::Vec3f corners[4] = {
        vn::math::Vec3f(a.x - offset.x, a.y - offset.y, 0.0F),
        vn::math::Vec3f(b.x - offset.x, b.y - offset.y, 0.0F),
        vn::math::Vec3f(b.x + offset.x, b.y + offset.y, 0.0F),
        vn::math::Vec3f(a.x + offset.x, a.y + offset.y, 0.0F),
    };
    for (const vn::math::Vec3f& corner : corners) {
        positions.push_back(corner);
        normals.emplace_back(0.0F, 0.0F, 1.0F);
    }
    indices.insert(indices.end(), { base, base + 1u, base + 2u, base, base + 2u, base + 3u });
}

inline void MeshRegionOverlay::appendSide(std::vector<vn::math::Vec3f>& positions,
                                          std::vector<vn::math::Vec3f>& normals,
                                          std::vector<std::uint32_t>& indices, const vn::math::Point3f& a,
                                          const vn::math::Point3f& b, const bool dashed)
{
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double length = std::sqrt(dx * dx + dy * dy);
    if (!(length > 1.0e-6)) {
        return;
    }
    if (!dashed) {
        appendSegment(positions, normals, indices, a, b);
        return;
    }
    const double ux = dx / length;
    const double uy = dy / length;
    for (double start = 0.0; start < length; start += kDashLength + kDashGap) {
        const double end = std::min(start + kDashLength, length);
        if (end <= start) {
            break;
        }
        const vn::math::Point3f dash_a(static_cast<float>(a.x + ux * start), static_cast<float>(a.y + uy * start), 0.0F);
        const vn::math::Point3f dash_b(static_cast<float>(a.x + ux * end), static_cast<float>(a.y + uy * end), 0.0F);
        appendSegment(positions, normals, indices, dash_a, dash_b);
    }
}

inline void MeshRegionOverlay::rebuildOutline(const MeshBoxPreview& preview)
{
    const auto      x0 = static_cast<float>(preview.rect.xmin);
    const auto      y0 = static_cast<float>(preview.rect.ymin);
    const auto      x1 = static_cast<float>(preview.rect.xmax);
    const auto      y1 = static_cast<float>(preview.rect.ymax);
    const bool      dashed = preview.rule == MeshRegionRule::Crossing;

    std::vector<vn::math::Vec3f> positions;
    std::vector<vn::math::Vec3f> normals;
    std::vector<std::uint32_t>   indices;
    const vn::math::Point3f      top_left(x0, y0, 0.0F);
    const vn::math::Point3f      top_right(x1, y0, 0.0F);
    const vn::math::Point3f      bottom_right(x1, y1, 0.0F);
    const vn::math::Point3f      bottom_left(x0, y1, 0.0F);
    material_->setBaseColor(tintForMode(preview.mode));
    if (x0 == x1 && y0 == y1) {
        clearOutlineGeometry();
        return;
    }
    if (x0 == x1) {
        appendSide(positions, normals, indices, top_left, bottom_left, dashed);
    }
    else if (y0 == y1) {
        appendSide(positions, normals, indices, top_left, top_right, dashed);
    }
    else {
        appendSide(positions, normals, indices, top_left, top_right, dashed);
        appendSide(positions, normals, indices, top_right, bottom_right, dashed);
        appendSide(positions, normals, indices, bottom_right, bottom_left, dashed);
        appendSide(positions, normals, indices, bottom_left, top_left, dashed);
    }

    if (positions.empty()) {
        clearOutlineGeometry();
        return;
    }
    outline_->setPositions(vn::graphics::packAttribute(positions));
    outline_->setNormals(vn::graphics::packAttribute(normals));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Triangles;
    primitive.indices  = vn::graphics::Primitive::IndexSpan::whole(vn::graphics::packIndices(indices));
    outline_->setPrimitive(0u, std::move(primitive));
    outline_->setVisible(true);
}

} // namespace meshstudio

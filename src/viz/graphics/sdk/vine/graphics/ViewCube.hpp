#pragma once
#include "graphics_global.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Vector3.hpp>

#include "FrameUpdate.hpp"
#include "ViewNavigationChrome.hpp"
#include "ViewOrientation.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

class Camera;
class Geometry;
class Light;
class Scene;

/// @brief Default side of the ViewCube's square box, in LOGICAL pixels (converted to device pixels through the
/// configured pixel ratio when the box is laid out).
inline constexpr int kViewCubeBoxSize = 88;

/**
 * @brief One hit region of the ViewCube: a face, an edge or a corner, named by its outward axis signs.
 *
 * @details
 * - The 26 valid cells are every triple in `{-1, 0, 1}³` except `(0, 0, 0)`: one non-zero component is a face, two
 *   an edge, three a corner. The sign vector is also the direction from the cube centre towards the feature, so one
 *   value serves geometry, hit testing and the navigation target (`viewCubeOrientation`).
 * - A cell is a pure value: no lifetime, no ownership and no camera.
 */
struct VN_GRAPHICS_API ViewCubeCell {
    std::int8_t x{ 0 }; ///< Sign along X (-1, 0 or 1).
    std::int8_t y{ 0 }; ///< Sign along Y (-1, 0 or 1).
    std::int8_t z{ 0 }; ///< Sign along Z (-1, 0 or 1).

    /**
     * @brief Checks that each component is in `{-1, 0, 1}` and not all three are zero.
     *
     * @return true when the triple names a face, edge or corner cell.
     */
    bool isValid() const noexcept;

    /**
     * @brief Gets the number of non-zero components (1 face, 2 edge, 3 corner; 0 for an invalid cell).
     *
     * @return The count of non-zero signs, or 0 for an invalid cell.
     */
    int featureCount() const noexcept;

    /**
     * @brief Gets the outward direction of the cell, normalised, or zero for an invalid cell.
     *
     * @return Unit direction from the cube centre towards the feature, or `(0, 0, 0)` when invalid.
     */
    vn::math::Vec3d direction() const noexcept;

    /**
     * @brief Compares every sign exactly.
     *
     * @param other Cell to compare with.
     * @return true when the three signs are equal.
     */
    friend bool operator==(const ViewCubeCell&, const ViewCubeCell&) noexcept = default;
};

/// @brief Number of valid ViewCube cells (6 faces + 12 edges + 8 corners).
inline constexpr std::size_t kViewCubeCellCount = 26;

/**
 * @brief Returns all 26 cells in the canonical order (faces, edges, corners).
 *
 * @return The cell table; the one list geometry, hit testing and tests share.
 */
VN_GRAPHICS_API std::array<ViewCubeCell, kViewCubeCellCount> viewCubeCells() noexcept;

/**
 * @brief Maps a ViewCube cell to the navigation orientation that looks at it.
 *
 * @details
 * - `eye_direction` is the normalised cell sign vector. `up` is the world `+Z` projected onto the plane perpendicular
 *   to it, so every face/edge/corner view is level; for the two pole cells (`±Z`) `+Y` is the canonical up.
 * - The mapping is one table-free function of the sign vector, so the geometry, the click target and the hover cell
 *   cannot disagree about which view a cell means.
 *
 * @param cell Cell to map.
 * @return The canonical orientation, or `std::nullopt` for an invalid cell.
 */
VN_GRAPHICS_API std::optional<ViewOrientation> viewCubeOrientation(ViewCubeCell cell) noexcept;

/**
 * @brief The interactive top-right orientation cube: HUD content, hit test and `ViewNavigationChrome`.
 *
 * @details
 * - ONE OBJECT, TWO ROLES: its scene, framing camera and layout draw the cube as a HUD overlay
 *   (`PassChain::addOverlay`), and its `ViewNavigationChrome` callbacks receive pointer input inside the cube's own
 *   rectangle (`SceneView::setNavigationChrome`). It is not a `Tool`: navigation chrome must remain available beside the
 *   active product tool.
 * - THE SOURCE CAMERA IS THE ONLY ORIENTATION OWNER: every `onFrame` mirrors the source camera's orientation
 *   (including roll) onto its private framing camera; clicking a cell asks the attached view to apply a
 *   `ViewOrientation` through the `ViewNavigation` bound at `onAttach()` and forwards it to
 *   `CameraManipulator::orientTo()`. The cube stores no second camera orientation and never writes the main camera
 *   itself.
 * - PARALLEL SHADED PRESENTATION: the private framing camera is an ORTHOGRAPHIC square camera whose window contains
 *   the unit cube at every orientation and is anchored to its projected silhouette's top/right bounds, so the visible
 *   cube touches the box's top/right edges and the shared margin is the visible gap to the area corner. The cube is
 *   shaded normally: six pastel axis faces with dark stroke axis letters, plus the twelve cube edges drawn as dark
 *   bars. No face grid is shown at rest. While a face/edge/corner block is hovered, the block is filled amber on the
 *   faces it touches, its outer boundary is outlined in dark ink, and the cube-edge segments passing through that
 *   block are hidden, so the wrapped block reads as one whole piece. Back faces and edges are withdrawn each frame.
 * - HIT TEST AND HIGHLIGHT ARE ONE ANSWER: `cellAt()` uses the framing camera that draws the cube and returns the
 *   cell under a pointer position; `onMove` highlights exactly that cell, and `onRelease` submits the cell under the
 *   release point. Pressing does not change anything.
 * - LAYOUT: `onSurfaceResized()` receives the LOGICAL surface size the host reports; the configured box side and
 *   margin are LOGICAL lengths too, converted with it through the pixel ratio into the DEVICE-pixel rectangle
 *   `boxViewport()` states for the HUD pass. `cellAt()` takes pointer coordinates in the host input unit (the same
 *   unit as `onSurfaceResized`) and converts through the same pixel ratio against `boxViewport()`, so a high-DPI
 *   display neither changes the cube's apparent size nor makes the hit rectangle disagree with the drawn one.
 * - OWNERSHIP: like every overlay content object, the cube is BORROWED by the chain and the view. The component that
 *   owns the view (appfw's Viewer or a low-level host) keeps the cube alive, attaches it through
 *   `SceneView::setNavigationChrome()` while its overlay is live, and withdraws it before either side is destroyed.
 *   The view binds the navigation surface; the input router sees only the cube's `ViewInputRegion` half as a
 *   transient event candidate and holds it while it owns a gesture or hover.
 *
 * @note
 * - The HUD pass uses `AttachmentPolicy::depthOnly()` + `DepthPolicy::TestAndWrite`: the cube self-occludes without
 *   being occluded by the scene. That policy clears the WHOLE depth attachment, so the pass belongs at the terminal
 *   HUD stage; no pass after it may depend on the scene's depth.
 */
class VN_GRAPHICS_API ViewCube : public Object, public FrameUpdate, public ViewNavigationChrome {
    VN_OBJECT_META_DECL;

  public:
    /** @brief Constructs the cube content, its framing camera and its 26 highlight patches. */
    ViewCube();

    /** @brief Destroys the cube (the owner withdraws the control and overlay registrations first). */
    ~ViewCube() override;

  public:
    /**
     * @brief Sets the on-screen box side in LOGICAL pixels.
     *
     * @details
     * - The side is converted once through the configured pixel ratio when the device-pixel box is laid out, so it
     *   keeps the same apparent size on high-DPI displays.
     *
     * @param size Positive logical side length (default kViewCubeBoxSize).
     */
    void setBoxSize(int size);

    /**
     * @brief Sets the ratio between logical surface size and device pixels.
     *
     * @param ratio Device pixel ratio (> 0); a non-positive value is ignored.
     */
    void setPixelRatio(double ratio);

    /**
     * @brief Sets the origin of the area this overlay lays its box out in, in DEVICE pixels.
     *
     * @param x Area origin x in device pixels.
     * @param y Area origin y in device pixels.
     */
    void setAreaOrigin(int x, int y);

    /**
     * @brief Sets the camera the cube mirrors (non-owning, through a weak handle).
     *
     * @param camera Source camera, or an empty handle to stop mirroring.
     */
    void setSourceCamera(const sptr<Camera>& camera);

    /**
     * @brief Gets the camera the cube mirrors, or an empty handle when unset.
     *
     * @return The source camera handle, or empty.
     */
    sptr<Camera> sourceCamera() const;

    /**
     * @brief Gets the content scene drawn by the cube (shared ownership with the cube).
     *
     * @return The HUD scene.
     */
    sptr<Scene> content() const;

    /**
     * @brief Gets the private framing camera that draws the cube (shared ownership with the cube).
     *
     * @details
     * - The camera is ORTHOGRAPHIC and framed by a square window wide enough to contain the unit cube at every
     *   orientation; the HUD pass states it as its camera and the hit test casts through it.
     *
     * @return The framing camera; the HUD pass states it as its camera.
     */
    sptr<Camera> camera() const;

    /**
     * @brief Gets the device-pixel rectangle the cube is drawn into (the HUD pass viewport).
     *
     * @details
     * - Top-right corner of the area with a margin; a zero rectangle means the area is too small for the cube and the
     *   overlay should be skipped (its empty-rectangle rule), and hit testing returns no cell.
     *
     * @return The box in device pixels, top-left origin.
     */
    Viewport boxViewport() const;

    /**
     * @brief Re-anchors the cube's box to the top-right corner for a new logical surface size.
     *
     * @details
     * - The size is the LOGICAL size the host reports to the view (the same number the pointer events use), and the
     *   configured box side and margin are logical lengths; the configured pixel ratio converts all of them here
     *   exactly once when the device viewport is derived.
     *
     * @param width  Surface width in logical pixels.
     * @param height Surface height in logical pixels.
     */
    void onSurfaceResized(int width, int height);

    /**
     * @brief Mirrors the source camera orientation and publishes the cube's content for the next frame.
     *
     * @param context This frame's context; unused by the cube (its work depends on the source camera).
     */
    void onFrame(const FrameContext& context) override;

    /**
     * @brief Resolves the cell under a pointer position in the input unit (logical surface pixels).
     *
     * @details
     * - The ray is built from the cube's framing camera - the same orthographic projection the HUD pass draws - at
     *   the normalised position inside `boxViewport()`. The cube is the unit cube `[-1, 1]³`; the nearest surface hit
     *   is classified by how close its coordinates are to the cube edges/corners, at the same band the hover block
     *   boundaries follow.
     * - A pointer outside the box, an empty box, or a missing hit answers `std::nullopt`.
     *
     * @param x Pointer x in the host input unit (the unit of onSurfaceResized and pointer events).
     * @param y Pointer y in the host input unit.
     * @return The hit cell, or no value.
     */
    std::optional<ViewCubeCell> cellAt(double x, double y) const;

    /**
     * @brief Gets the cell currently highlighted, or no value when none is.
     *
     * @return The hovered cell.
     */
    std::optional<ViewCubeCell> hoveredCell() const noexcept;

  public:
    /**
     * @brief Tests whether the pointer lies on one of the cube's cells (the interactive rectangle).
     *
     * @param x Pointer x in the host input unit.
     * @param y Pointer y in the host input unit.
     * @return true when @ref cellAt resolves a cell for the pointer.
     */
    bool contains(double x, double y) const override;

    /**
     * @brief Stores the view navigation surface bound while the cube is attached to a view.
     *
     * @param navigation Live navigation command surface, borrowed until onDetach().
     */
    void onAttach(ViewNavigation& navigation) override;

    /** @brief Drops the navigation surface and clears any hover or pending visual state. */
    void onDetach() override;

    /**
     * @brief Declines non-left buttons and arms a release-claimed click for the left button.
     *
     * @details
     * - The router offers a press only when `contains()` is true, so every press that reaches this callback starts
     *   inside the interactive rectangle.
     *
     * @param event The press event.
     * @return `Claim::OnRelease` for the left button, otherwise `Claim::None`.
     */
    Tool::Claim onPress(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Commits the cell under the release point through the attached view's orientation command.
     *
     * @param event The release event.
     */
    void onRelease(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Updates the hovered cell to the cell under the pointer.
     *
     * @param event The pointer move event.
     */
    void onMove(const vn::windowing::MouseEvent& event) override;

    /**
     * @brief Clears the hover highlight when a gesture is cancelled.
     *
     * @param reason Why the gesture ended.
     */
    void onCancel(Tool::CancelReason reason) override;

    /** @brief Clears the hover highlight when the pointer leaves the cube. */
    void onHoverLeave() override;

  private:
    /// Mirrors the source camera's orientation (roll included) onto the framing camera, lights the visible side and
    /// refreshes hidden-line visibility.
    void applyMirror();

    /// Places the cube's projected silhouette against the top-right edges of the square framing window.
    void anchorFramingWindow();

    /// Shows front-facing face geometry and the cube-edge segments adjacent to a visible face, except the segments
    /// passing through the hovered block.
    void updateVisibility();

    /**
     * @brief Sets the highlighted cell and toggles the highlight patch visibility.
     *
     * @details
     * - The same value is a no-op. Invalid cells clear the highlight. The visibility change becomes part of the next
     *   frame through `onFrame()`'s publication.
     *
     * @param cell Cell to highlight, or `std::nullopt` to clear.
     */
    void setHoveredCell(std::optional<ViewCubeCell> cell);

    /// Builds the cube scene graph once: the face/edge body, 26 hidden highlight blocks, light rig.
    void rebuild();

    /// Rebuilds and shows only the highlight block for @p cell (or hides every block for no cell).
    void applyHoverVisual();

    /// Owned orthographic framing camera (shared with the HUD pass declaration).
    sptr<Camera> camera_;
    /// Owned HUD content scene.
    sptr<Scene> content_;
    /// The six face geometries (pastel fill and axis letter), in +X/-X/+Y/-Y/+Z/-Z order.
    std::array<sptr<Geometry>, 6> faces_{};
    /// The 36 cube-edge segment bars (twelve edges split at the cell band), in `edgeSegmentSpecs()` order.
    std::array<sptr<Geometry>, 36> edge_segments_{};
    /// The 26 hover highlight geometries, in `viewCubeCells()` order.
    std::array<sptr<Geometry>, kViewCubeCellCount> highlights_{};
    /// Light rig shading the cube; the key light follows the camera so the visible faces stay readable.
    sptr<Light> ambient_;
    sptr<Light> key_light_;
    /// Source camera followed each frame (weak; the view or host owns it).
    wptr<Camera> source_camera_;
    /// Navigation surface bound by onAttach() while the cube is attached; null outside an attachment.
    rptr<ViewNavigation> navigation_ = nullptr;
    /// The box the cube is drawn into, in device pixels (see boxViewport).
    Viewport box_{};
    /// The highlighted cell; no value draws no highlight patch.
    std::optional<ViewCubeCell> hovered_;
    double                      pixel_ratio_ = 1.0;
    int                         size_px_     = kViewCubeBoxSize;
    int                         surface_w_   = 0;
    int                         surface_h_   = 0;
    int                         area_x_      = 0;
    int                         area_y_      = 0;
};

VN_GRAPHICS_NS_END

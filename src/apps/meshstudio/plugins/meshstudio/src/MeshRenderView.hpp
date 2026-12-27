#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QWidget>

#include <QVBoxLayout>

#include <vine/Ptr.hpp>
#include <vine/Signal.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Selection.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "MeshDocument.hpp"
#include "MeshHighlight.hpp"
#include "MeshPickTool.hpp"
#include "MeshScene.hpp"
#include "MeshSelection.hpp"

namespace meshstudio
{

/**
 * @brief One mesh document's view: render surface, camera/framing and the thin wiring of interaction to state.
 *
 * @details
 * - One document has one view and its own resources: render control, `SceneView`, camera and scene. A view builds
 *   its scene lazily on first activation, keeps the camera across tab switches, and owns the click/key tool
 *   (`MeshPickTool`) that turns a released click or product chord back into selection.
 * - The view delegates the three non-render concerns to the product modules:
 *   - `MeshScene` builds the scene root, model node table and leaf placements;
 *   - `MeshSelection` owns the typed selection sets and active `SelectionDomain`;
 *   - `MeshHighlight` applies the selection to the scene through cached material bindings and overlays.
 *   The view itself holds only what depends on the render control (scene, recipe, lighting, camera) plus node
 *   visibility, and it translates `SelectionChange` into its public signals.
 * - Selection and visibility are view state addressed by model indices/addresses, never scene pointers: the scene
 *   is rebuilt on every content change and the model index survives. Commands and the structure panel read/write
 *   the same view API.
 */
class MeshRenderView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /**
     * @brief Builds a model view with its own render surface.
     *
     * @param document Mesh document to present; its lifetime outlives the view.
     */
    explicit MeshRenderView(MeshDocument& document)
      : DocumentView(document, new QWidget())
      , document_(&document)
      , pick_tool_(std::make_unique<MeshPickTool>(
          [this](const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event) { handlePick(context, event); },
          [this](const vn::windowing::KeyEvent& event) { return handleKey(event); }))
    {
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());
        document_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onDocumentChanged(); });
    }

    ~MeshRenderView() override
    {
        // The tool is only borrowed by the input router; cancel the running gesture and deactivate it while the
        // tool, callbacks and view are still whole (a destructor never invokes client code).
        if (view_ != nullptr) {
            view_->deactivateTool();
        }
    }

  public:
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    void activate() override;
    void deactivate() override;

    vn::appfw::gui::Viewer* viewer() const override
    {
        return control_->viewer();
    }

    void requestFrame() override
    {
        control_->requestFrame();
    }

    /**
     * @brief This view's own render control (product/test accessor; commands go through `viewer()`).
     *
     * @return The control; lifetime equals this view.
     */
    vn::appfw::gui::RenderControl* renderControl() const
    {
        return control_;
    }

    /// @return Selected model node index, or null when no node is selected.
    std::optional<std::uint32_t> selectedNode() const
    {
        return selection_.selectedNode();
    }

    /// @return Active selection domain (Node or Triangle).
    SelectionDomain activeSelectionDomain() const noexcept
    {
        return selection_.activeDomain();
    }

    /**
     * @brief Switches the active selection domain and applies the domain-group rules.
     *
     * @details
     * - `Node` and `Triangle` are exclusive groups, so switching to one clears the other through the shared
     *   framework rule.
     *
     * @param domain New active selection domain.
     */
    void setActiveSelectionDomain(SelectionDomain domain);

    /// Fires when the active selection domain changes (API, panel or key chord).
    vn::Signal<MeshRenderView&> activeSelectionDomainChanged;

    /// @return Selected triangles addressed by (entry index, triangle ordinal).
    std::span<const meshstudio::kit::TriangleRef> selectedTriangles() const
    {
        return selection_.selectedTriangles();
    }

    /**
     * @brief Applies one selection mode to one triangle.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry's mesh.
     * @param mode     Selection mode; defaults to replacing the set.
     */
    void selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode = SelectionMode::Replace);

    /// Clears the triangle selection and removes its highlight overlay.
    void clearTriangleSelection();

    /// Fires when triangle selection changes (pick, clear or content rebuild).
    vn::Signal<MeshRenderView&> triangleSelectionChanged;

    /**
     * @brief Selects one model node and highlights every leaf it draws.
     *
     * @details
     * - Selecting a node is a `Node`-domain act: it clears the triangle selection and selects `Node`.
     * - A node with no scene node clears the selection instead; the node selection survives a rebuild by model index
     *   and is dropped only when the node disappears.
     *
     * @param index Model node index.
     */
    void selectNode(std::uint32_t index);

    /// Clears every selection fact (node and triangles); the active domain is kept.
    void clearSelection();

    /**
     * @brief Hides or shows one model node's subtree.
     *
     * @details
     * - Visibility is view state and never dirties the document. Hidden node indices survive scene rebuilds and are
     *   re-applied to the new scene nodes.
     *
     * @param index   Model node index.
     * @param visible false hides the node and its subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /// @return Whether the node's own visibility flag is set (an ancestor may still hide it).
    bool isNodeVisible(std::uint32_t index) const
    {
        return !hidden_.contains(index);
    }

    /// @return Number of model node slots in the scene table.
    std::uint32_t nodeCount() const
    {
        return static_cast<std::uint32_t>(scene_.nodeCount());
    }

    /**
     * @brief Aims the camera at one model node's world box.
     *
     * @param index Model node index.
     * @return true when the node exists and the camera was reframed.
     */
    bool frameNode(std::uint32_t index);

    /// Fires when node selection changes (selection, clear or rebuild drop).
    vn::Signal<MeshRenderView&> selectionChanged;

    /// Sentinel for "no selected node".
    static constexpr std::uint32_t kNoNode = 0xFFFFFFFFu;

    /// @return Frame-rate readout pass, or null before the view has a pass chain.
    vn::rptr<vn::graphics::FpsOverlay> fpsOverlay() const
    {
        auto* view = view_.get();
        const auto pipeline = view != nullptr ? view->chain() : vn::sptr<vn::graphics::PassChain>{};
        return pipeline != nullptr
                 ? vn::obj_cast<vn::graphics::FpsOverlay>(
                     pipeline->overlayContent(vn::String(vn::graphics::BuiltinPipeline::kStatsRole)))
                 : nullptr;
    }

  private:
    /// Builds the scene tables and installs the root, recipe and retained visibility on the render control.
    void buildScene();

    /// Document content changed: cancel gestures, drop old highlight state, rebuild and redraw.
    void onDocumentChanged();

    /**
     * @brief Resolves one click through the active selection domain and updates selection.
     *
     * @param context Live view facts (camera, extent, presented picture, main scene).
     * @param event Click event; its modifiers map through `appfw::selectionModeFor()`.
     */
    void handlePick(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event);

    /**
     * @brief Handles product key chords while the view is active.
     *
     * @details
     * - Bare 1/2 (top row or numpad) switch Node/Triangle; modified digits stay with the host.
     *
     * @param event Key event.
     * @return true when consumed.
     */
    bool handleKey(const vn::windowing::KeyEvent& event);

    /// Rebuilds every highlight from the current selection and scene tables.
    void refreshHighlights();

    /// Applies one selection change: refreshes visuals when needed, emits signals and optionally requests a frame.
    void applySelectionChange(const SelectionChange& change, bool render_frame = true);

    /// Emits the public signals named by @p change.
    void emitSelectionChange(const SelectionChange& change);

    /// Installs the studio lighting rig on one scene when it has none.
    static void addLighting(vn::graphics::Scene& scene);

  private:
    MeshDocument*                 document_   = nullptr;
    vn::appfw::gui::RenderControl* control_ = nullptr;
    /// Click/key tool owned by the view and borrowed by the input router.
    std::unique_ptr<MeshPickTool> pick_tool_;
    /// Document content subscription; freed with this view.
    vn::Connection document_connection_;
    /// The control's SceneView (owned by the render control), used to install the scene/tool.
    vn::sptr<vn::graphics::SceneView> view_;
    /// Built scene facts: root, node table and placements.
    MeshScene scene_;
    /// Complete selection state and domain rules.
    MeshSelection selection_;
    /// View-owned highlight scene resources and apply pass.
    MeshHighlight highlight_;
    /// Camera fitted to the whole model once after first activation.
    bool fitted_ = false;
    /// Hidden model node indices; view state retained across scene rebuilds.
    std::unordered_set<std::uint32_t> hidden_;
};

inline void MeshRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // The scene is this view's, but building retries until the control is laid out: install once.
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

inline void MeshRenderView::emitSelectionChange(const SelectionChange& change)
{
    if (hasNodeSelectionChange(change)) {
        selectionChanged.trigger(*this);
    }
    if (change.activeDomainChanged()) {
        activeSelectionDomainChanged.trigger(*this);
    }
    if (hasTriangleSelectionChange(change)) {
        triangleSelectionChanged.trigger(*this);
    }
}

inline void MeshRenderView::applySelectionChange(const SelectionChange& change, const bool render_frame)
{
    if (!change.any()) {
        return;
    }
    const bool visual = change.anyDomainChanged();
    if (visual) {
        refreshHighlights();
    }
    emitSelectionChange(change);
    if (render_frame && visual && control_ != nullptr) {
        control_->renderFrame();
    }
}

inline void MeshRenderView::refreshHighlights()
{
    MeshHighlightContext context;
    context.model     = document_ != nullptr ? document_->model() : nullptr;
    context.scene     = &scene_;
    context.selection = &selection_;
    highlight_.apply(context);
}

inline void MeshRenderView::setActiveSelectionDomain(SelectionDomain domain)
{
    applySelectionChange(selection_.setActiveDomain(domain));
}

inline void MeshRenderView::selectNode(std::uint32_t index)
{
    applySelectionChange(selection_.selectNode(scene_.hasNode(index) ? std::optional<std::uint32_t>(index) : std::nullopt));
}

inline void MeshRenderView::clearSelection()
{
    applySelectionChange(selection_.clearAll());
}

inline void MeshRenderView::setNodeVisible(std::uint32_t index, bool visible)
{
    if (index >= scene_.nodeCount() || !scene_.hasNode(index)) {
        return;
    }
    if (visible) {
        hidden_.erase(index);
    }
    else {
        hidden_.insert(index);
    }
    scene_.setNodeVisible(index, visible);
    refreshHighlights();
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline bool MeshRenderView::frameNode(std::uint32_t index)
{
    if (view_ == nullptr) {
        return false;
    }
    const vn::sptr<vn::graphics::Node> node = scene_.nodeForFrame(index);
    if (node == nullptr) {
        return false;
    }
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
    if (manipulator == nullptr || !manipulator->fitToBox(node->boundingBox())) {
        return false;
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    return true;
}

inline bool MeshRenderView::handleKey(const vn::windowing::KeyEvent& event)
{
    if (!event.pressed || event.repeat) {
        return false;
    }
    if (event.modifiers != vn::windowing::ModifierKey::None) {
        return false;
    }
    switch (event.code) {
    case vn::windowing::KeyCode::D1:
    case vn::windowing::KeyCode::Numpad1:
        setActiveSelectionDomain(SelectionDomain::Node);
        return true;
    case vn::windowing::KeyCode::D2:
    case vn::windowing::KeyCode::Numpad2:
        setActiveSelectionDomain(SelectionDomain::Triangle);
        return true;
    default: return false;
    }
}

inline void MeshRenderView::handlePick(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)
{
    if (view_ == nullptr || control_ == nullptr) {
        return;
    }

    const SelectionMode mode = vn::appfw::selectionModeFor(event.modifiers);
    const SelectionDomain domain = selection_.activeDomain();
    const std::uint32_t mask = vn::graphics::kAllLayers & ~MeshPickTool::kOverlayLayer;

    const vn::graphics::RayIntersectionResult hit = context.picker().pick(event.x, event.y, mask);
    if (!hit.hit || hit.geometry == nullptr) {
        if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearAll());
        }
        return;
    }

    const MeshPlacement* const placement = scene_.placementOf(hit.geometry.get());
    const bool triangle_target = domain == SelectionDomain::Triangle || mode != SelectionMode::Replace;
    if (triangle_target && placement != nullptr && hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
        if (domain == SelectionDomain::Triangle) {
            applySelectionChange(selection_.selectTriangle(placement->entry,
                                                            static_cast<std::uint32_t>(hit.triangleIndex), mode));
        }
        else {
            // Node-mode modified clicks target the triangle under the cursor through the product chord; the active
            // domain (Node) stays unchanged so a following plain click still selects a node.
            applySelectionChange(selection_.selectTriangleChord(
              placement->entry, static_cast<std::uint32_t>(hit.triangleIndex), mode));
        }
        return;
    }

    SelectionChange change = selection_.clearTriangleSelection();
    if (placement == nullptr) {
        change |= selection_.clearNodeSelection();
    }
    else {
        change |= selection_.selectNode(placement->node);
    }
    applySelectionChange(change);
}

inline void MeshRenderView::selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode)
{
    applySelectionChange(selection_.selectTriangle(entry, triangle, mode));
}

inline void MeshRenderView::clearTriangleSelection()
{
    applySelectionChange(selection_.clearTriangleSelection());
}

inline void MeshRenderView::buildScene()
{
    const vn::models::Model* source = document_ != nullptr ? document_->model() : nullptr;
    if (source == nullptr) {
        scene_.clear();
        emitSelectionChange(selection_.clearAll());
        return;
    }

    scene_.build(*source);
    SelectionChange pending;
    if (!scene_.hasRoot()) {
        // Nothing draws in this model, so no selection can address something that exists.
        pending |= selection_.clearAll();
        emitSelectionChange(pending);
        return;
    }

    view_ = control_ != nullptr ? control_->view() : nullptr;
    if (view_ == nullptr) {
        emitSelectionChange(pending);
        return;
    }

    view_->activateTool(pick_tool_.get());

    auto main_scene = view_->scene();
    main_scene->setName(document_ != nullptr ? document_->title() : vn::String());
    main_scene->setRoot(scene_.root());
    addLighting(*main_scene);

    // Retained view state: hidden node indices are re-applied to the new scene table.
    for (const std::uint32_t index : hidden_) {
        if (scene_.hasNode(index)) {
            scene_.setNodeVisible(index, false);
        }
    }
    if (const auto node = selection_.selectedNode(); node.has_value() && !scene_.hasNode(*node)) {
        pending |= selection_.clearNodeSelection();
    }

    // Frame-rate readout stays a recipe field.
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.stats_overlay                  = true;
    control_->setRecipe(recipe);

    refreshHighlights();
    emitSelectionChange(pending);
}

inline void MeshRenderView::onDocumentChanged()
{
    // Content is about to be replaced: cancel the running gesture before its geometry disappears.
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
    }
    highlight_.clearScene();
    const SelectionChange change = selection_.clearTriangleSelection();
    if (hasTriangleSelectionChange(change)) {
        triangleSelectionChanged.trigger(*this);
    }
    if (view_ == nullptr) {
        return; // Not yet activated; activate() will build the scene from the new model.
    }
    if (auto scene = view_->scene()) {
        scene->setRoot(vn::sptr<vn::graphics::Node>{});
    }
    scene_.clear();
    buildScene();
    control_->renderFrame();
}

inline void MeshRenderView::activate()
{
    if (view_ == nullptr) {
        buildScene();
    }
    if (view_ == nullptr) {
        return; // Empty document: nothing to present.
    }

    control_->init();
    if (!fitted_) {
        control_->fitToScreen();
        fitted_ = true;
    }
    control_->renderFrame();
}

inline void MeshRenderView::deactivate()
{
    // Switching documents is a focus loss for this 3D surface: end the running gesture without committing anything.
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
}

/**
 * @brief View factory registered for the `"model"` type.
 *
 * @param document Document to present.
 * @return A new view (caller owns it), or null when @p document is not a MeshDocument.
 */
inline std::unique_ptr<vn::appfw::gui::DocumentView> createRenderView(vn::appfw::Document& document)
{
    auto* mesh_document = dynamic_cast<MeshDocument*>(&document);
    if (mesh_document == nullptr) {
        return nullptr;
    }
    return std::make_unique<MeshRenderView>(*mesh_document);
}

} // namespace meshstudio

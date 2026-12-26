#pragma once

#include <algorithm>
#include <cmath>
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
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "ModelDocument.hpp"
#include "ModelHighlight.hpp"
#include "ModelPickTool.hpp"
#include "ModelScene.hpp"
#include "ModelSelection.hpp"

namespace meshstudio
{

/**
 * @brief One model document's view: render surface, camera/framing and the thin wiring of interaction to state.
 *
 * @details
 * - One document has one view and its own resources: render control, `SceneView`, camera and scene. A view builds
 *   its scene lazily on first activation, keeps the camera across tab switches, and owns the click/key tool
 *   (`ModelPickTool`) that turns a released click or product chord back into selection.
 * - The view delegates the three non-render concerns to the product modules:
 *   - `ModelScene` builds the face/edge roots, node tables, placement display map and depth/line state;
 *   - `ModelSelection` owns the typed selection sets, active `SelectionDomain` and the shared domain-group rules;
 *   - `ModelHighlight` applies the selection to the scene through cached material bindings and overlays.
 *   The view itself holds only what depends on the render control (scenes, recipe, lighting, camera) plus node
 *   visibility, and it translates `SelectionChange` into its public signals and frame requests.
 * - Selection and visibility are view state addressed by model indices/addresses, never scene pointers: the scene
 *   is rebuilt on every content change and the model index survives. Commands and the structure panel read/write
 *   the same view API.
 */
class ModelRenderView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /**
     * @brief Builds a model view with its own render surface.
     *
     * @param document Model document to present; its lifetime outlives the view.
     */
    explicit ModelRenderView(ModelDocument& document)
      : DocumentView(document, new QWidget())
      , model_(&document)
      , pick_tool_(std::make_unique<ModelPickTool>(
          [this](const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event) { handlePick(context, event); },
          [this](const vn::windowing::KeyEvent& event) { return handleKey(event); }))
    {
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());
        model_connection_ = model_->changed.connect([this](vn::appfw::ContentDocument&) { onModelChanged(); });
    }

    ~ModelRenderView() override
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

    /// @return Active selection domain (Part, Face, Edge or Triangle).
    SelectionDomain activeSelectionDomain() const noexcept
    {
        return selection_.activeDomain();
    }

    /**
     * @brief Switches the active selection domain and applies the domain-group rules.
     *
     * @details
     * - `Face` and `Edge` retain each other's bitsets; `Part` and `Triangle` are exclusive groups, so switching to
     *   or from them clears the other groups through the shared framework rule.
     *
     * @param domain New active selection domain.
     */
    void setActiveSelectionDomain(SelectionDomain domain);

    /// @return Headless element selection state (face/edge bitsets).
    const ElementSelection& elementSelection() const noexcept
    {
        return selection_.elements();
    }

    /// @return Product display map of the current scene; empty for a topology-less model.
    const ElementDisplayMap& elementDisplayMap() const noexcept
    {
        return scene_.displayMap();
    }

    /**
     * @brief Applies one selection mode to a B-rep element in its kind's set.
     *
     * @details
     * - The address must be tessellated and have at least one visible placement; otherwise it is ignored. `Replace`,
     *   `Add` and `Toggle` clear the point groups and make the element domain active; `Remove` only removes the
     *   address from its kind's bitset.
     *
     * @param address Element address.
     * @param mode    Selection mode; defaults to replacing that kind's set.
     */
    void selectElement(ElementAddress address, SelectionMode mode = SelectionMode::Replace);

    /// Clears face and edge element selection (node/triangle selection is untouched).
    void clearElementSelection();

    /// Ctrl+A: selects every visible element of the active face/edge kind.
    void selectAllVisibleElements();

    /// Fires when the active selection domain changes (API, panel or key chord).
    vn::Signal<ModelRenderView&> activeSelectionDomainChanged;

    /// Fires when element selection or the scene's element mapping changes.
    vn::Signal<ModelRenderView&> elementSelectionChanged;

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
    vn::Signal<ModelRenderView&> triangleSelectionChanged;

    /**
     * @brief Selects one model node and highlights every leaf it draws.
     *
     * @details
     * - Selecting a node is a point-domain act: it clears element selection, selects Part and clears triangles.
     * - A node with no scene node clears the selection instead; the node selection survives a rebuild by model index
     *   and is dropped only when the part disappears.
     *
     * @param index Model node index.
     */
    void selectNode(std::uint32_t index);

    /// Clears every selection domain (node, triangles and elements); the active domain is kept.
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

    /// @return Number of model node slots in the scene tables.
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
    vn::Signal<ModelRenderView&> selectionChanged;

    /// Sentinel for "no selected node".
    static constexpr std::uint32_t kNoNode = 0xFFFFFFFFu;

    /// Pick radius in pixels for the generic line/segment query used by edge selection.
    static constexpr double kEdgePickTolerancePixels = 6.0;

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
    /// Builds the scene tables and installs roots, recipe and retained visibility on the render control.
    void buildScene();

    /// Document content changed: cancel gestures, drop old highlight state, rebuild and redraw.
    void onModelChanged();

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
     * - Ctrl+A selects every visible element of the active face/edge kind.
     * - Bare 1/2/3/4 (top row or numpad) switch Part/Face/Edge/Triangle; modified digits stay with the host.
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

    /// @return true when @p address has at least one visible placement in the current scene.
    [[nodiscard]] bool elementHasVisiblePlacement(ElementAddress address) const;

    /// @return true when a display-map placement passes its scene's visibility gate.
    [[nodiscard]] bool placementIsVisible(std::uint32_t placement_index) const;

    /// Installs the studio lighting rig on one scene when it has none.
    static void addLighting(vn::graphics::Scene& scene);

  private:
    ModelDocument*                 model_   = nullptr;
    vn::appfw::gui::RenderControl* control_ = nullptr;
    /// Click/key tool owned by the view and borrowed by the input router.
    std::unique_ptr<ModelPickTool> pick_tool_;
    /// Document content subscription; freed with this view.
    vn::Connection model_connection_;
    /// The control's SceneView (owned by the render control), used to install scenes/tool.
    vn::sptr<vn::graphics::SceneView> view_;
    /// Product-owned forward-only scene holding edge placements when the model has both faces and edges.
    vn::sptr<vn::graphics::Scene> edge_scene_;
    /// Built scene facts: roots, node tables, placements and display map.
    ModelScene scene_;
    /// Complete selection state and domain rules.
    ModelSelection selection_;
    /// View-owned highlight scene resources and apply pass.
    ModelHighlight highlight_;
    /// Camera fitted to the whole model once after first activation.
    bool fitted_ = false;
    /// Hidden model node indices; view state retained across scene rebuilds.
    std::unordered_set<std::uint32_t> hidden_;
};

inline void ModelRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // The scene is this view's, but building retries until the control is laid out: install once.
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

inline void ModelRenderView::emitSelectionChange(const SelectionChange& change)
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
    if (hasElementSelectionChange(change)) {
        elementSelectionChanged.trigger(*this);
    }
}

inline void ModelRenderView::applySelectionChange(const SelectionChange& change, bool render_frame)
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

inline void ModelRenderView::refreshHighlights()
{
    ModelHighlightContext context;
    context.model              = model_ != nullptr ? model_->model() : nullptr;
    context.display_map        = &scene_.displayMap();
    context.selection          = &selection_;
    context.face_nodes         = scene_.faceNodes();
    context.edge_nodes         = scene_.edgeNodes();
    context.model_nodes        = &scene_.modelNodes();
    context.edge_scene_active  = scene_.splitEdgeScene();
    context.placement_visible  = [this](const std::uint32_t placement) { return placementIsVisible(placement); };
    highlight_.apply(context);
}

inline void ModelRenderView::setActiveSelectionDomain(SelectionDomain domain)
{
    applySelectionChange(selection_.setActiveDomain(domain));
}

inline void ModelRenderView::selectNode(std::uint32_t index)
{
    applySelectionChange(selection_.selectNode(scene_.hasNode(index) ? std::optional<std::uint32_t>(index) : std::nullopt));
}

inline void ModelRenderView::clearSelection()
{
    applySelectionChange(selection_.clearAll());
}

inline void ModelRenderView::setNodeVisible(std::uint32_t index, bool visible)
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

    const SelectionChange change =
      selection_.pruneHiddenElements(scene_.displayMap(), [this](const std::uint32_t placement) { return placementIsVisible(placement); });
    refreshHighlights();
    if (hasElementSelectionChange(change)) {
        elementSelectionChanged.trigger(*this);
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline bool ModelRenderView::frameNode(std::uint32_t index)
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

inline void ModelRenderView::selectElement(ElementAddress address, SelectionMode mode)
{
    if (!elementHasVisiblePlacement(address)) {
        return;
    }
    applySelectionChange(selection_.selectElement(address, mode));
}

inline void ModelRenderView::clearElementSelection()
{
    applySelectionChange(selection_.clearElementSelection());
}

inline bool ModelRenderView::elementHasVisiblePlacement(ElementAddress address) const
{
    if (scene_.displayMap().topology() == nullptr) {
        return false;
    }
    const std::span<const std::uint32_t> placement_ids = scene_.displayMap().placementsOf(address);
    return std::any_of(placement_ids.begin(), placement_ids.end(), [this](const std::uint32_t placement) {
        return placementIsVisible(placement);
    });
}

inline bool ModelRenderView::placementIsVisible(std::uint32_t placement_index) const
{
    const std::span<const ElementPlacement> placements = scene_.displayMap().placements();
    if (placement_index >= placements.size() || placements[placement_index].geometry == nullptr) {
        return false;
    }
    const ElementPlacement& placement = placements[placement_index];
    const vn::graphics::Scene* scene = placement.kind == ElementKind::Edge && scene_.splitEdgeScene() && edge_scene_ != nullptr
                                         ? edge_scene_.get()
                                         : (view_ != nullptr ? view_->scene().get() : nullptr);
    return scene != nullptr && placementVisible(placement.geometry.get(), *scene);
}

inline void ModelRenderView::selectAllVisibleElements()
{
    const std::optional<ElementKind> element_kind = elementKindOf(selection_.activeDomain());
    if (!element_kind.has_value() || scene_.displayMap().topology() == nullptr) {
        return;
    }
    const SelectionChange change =
      selection_.selectAllVisibleElements(*element_kind, scene_.displayMap(), [this](const std::uint32_t placement) {
          return placementIsVisible(placement);
      });
    applySelectionChange(change);
}

inline bool ModelRenderView::handleKey(const vn::windowing::KeyEvent& event)
{
    if (!event.pressed || event.repeat) {
        return false;
    }
    if (event.code == vn::windowing::KeyCode::A && vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control)) {
        selectAllVisibleElements();
        return true;
    }
    if (event.modifiers != vn::windowing::ModifierKey::None) {
        return false;
    }
    switch (event.code) {
    case vn::windowing::KeyCode::D1:
    case vn::windowing::KeyCode::Numpad1:
        setActiveSelectionDomain(SelectionDomain::Part);
        return true;
    case vn::windowing::KeyCode::D2:
    case vn::windowing::KeyCode::Numpad2:
        setActiveSelectionDomain(SelectionDomain::Face);
        return true;
    case vn::windowing::KeyCode::D3:
    case vn::windowing::KeyCode::Numpad3:
        setActiveSelectionDomain(SelectionDomain::Edge);
        return true;
    case vn::windowing::KeyCode::D4:
    case vn::windowing::KeyCode::Numpad4:
        setActiveSelectionDomain(SelectionDomain::Triangle);
        return true;
    default: return false;
    }
}

inline void ModelRenderView::handlePick(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)
{
    if (view_ == nullptr || control_ == nullptr) {
        return;
    }

    const SelectionMode mode = vn::appfw::selectionModeFor(event.modifiers);
    const SelectionDomain domain = selection_.activeDomain();
    const std::uint32_t mask = vn::graphics::kAllLayers & ~ModelPickTool::kOverlayLayer;

    if (const std::optional<ElementKind> element_kind = elementKindOf(domain);
        element_kind.has_value() && scene_.displayMap().topology() != nullptr) {
        std::optional<ElementAddress> address;
        if (*element_kind == ElementKind::Face) {
            const vn::graphics::RayIntersectionResult hit = context.picker().pick(event.x, event.y, mask);
            if (hit.hit && hit.geometry != nullptr && hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
                address = scene_.displayMap().resolve(hit.geometry.get(), hit.primitiveIndex, hit.triangleIndex);
            }
        }
        else if (vn::graphics::Scene* edge_scene =
                   scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_.get() : view_->scene().get();
                 edge_scene != nullptr) {
            const vn::graphics::Picker picker(context.camera(), edge_scene, context.pixelExtent(), context.presentedCamera());
            const vn::graphics::LineIntersectionResult hit =
              picker.pickLine(event.x, event.y, kEdgePickTolerancePixels, mask);
            if (hit.hit && hit.geometry != nullptr) {
                address = scene_.displayMap().resolve(hit.geometry.get(), hit.primitiveIndex, hit.segmentIndex);
            }
        }
        if (address.has_value() && address->kind == *element_kind) {
            selectElement(*address, mode);
        }
        else if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearElementSelection(*element_kind));
        }
        return;
    }

    const vn::graphics::RayIntersectionResult hit = context.picker().pick(event.x, event.y, mask);
    if (!hit.hit || hit.geometry == nullptr) {
        if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearPointSelection());
        }
        return;
    }

    const ElementPlacement* const placement = scene_.displayMap().placementOf(hit.geometry.get());
    const bool triangle_target = domain == SelectionDomain::Triangle || mode != SelectionMode::Replace;
    if (triangle_target && placement != nullptr && hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
        if (domain == SelectionDomain::Triangle) {
            applySelectionChange(selection_.selectTriangle(placement->entry,
                                                            static_cast<std::uint32_t>(hit.triangleIndex), mode));
        }
        else {
            // Part-mode modified clicks target the triangle under the cursor through the product chord; the active
            // domain (Part) stays unchanged so a following plain click still selects the part.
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

inline void ModelRenderView::selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode)
{
    applySelectionChange(selection_.selectTriangle(entry, triangle, mode));
}

inline void ModelRenderView::clearTriangleSelection()
{
    applySelectionChange(selection_.clearTriangleSelection());
}

inline void ModelRenderView::buildScene()
{
    const vn::sptr<const vn::brep::TopologyMap> topology =
      model_ != nullptr ? model_->sharedTopologyMap() : vn::sptr<const vn::brep::TopologyMap>{};
    SelectionChange pending = selection_.syncTopology(topology);

    const vn::models::Model* source = model_ != nullptr ? model_->model() : nullptr;
    if (source == nullptr) {
        scene_.clear();
        emitSelectionChange(pending);
        return;
    }

    scene_.build(*source, topology);
    if (!scene_.hasRoots()) {
        // Nothing draws in this model, so no element placement can keep an element selected.
        pending |= selection_.clearElementSelection();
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
    main_scene->setName(model_ != nullptr ? model_->title() : vn::String());
    main_scene->setRoot(scene_.mainRoot());
    addLighting(*main_scene);

    if (scene_.splitEdgeScene()) {
        if (edge_scene_ == nullptr) {
            edge_scene_ = vn::make_shared<vn::graphics::Scene>();
        }
        edge_scene_->setName(model_ != nullptr ? model_->title() : vn::String());
        edge_scene_->setRoot(scene_.edgeRoot());
        if (!edge_scene_->hasLights()) {
            edge_scene_->addLighting(vn::graphics::LightRig::studio());
        }
    }
    else if (edge_scene_ != nullptr) {
        edge_scene_->clear();
    }

    // Retained view state: hidden node indices are re-applied to the new scene tables.
    for (const std::uint32_t index : hidden_) {
        if (scene_.hasNode(index)) {
            scene_.setNodeVisible(index, false);
        }
    }
    if (const auto node = selection_.selectedNode(); node.has_value() && !scene_.hasNode(*node)) {
        pending |= selection_.clearNodeSelection();
    }

    // Frame-rate readout stays a recipe field; transparent carries the edge scene when it is split out.
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.stats_overlay                  = true;
    recipe.transparent =
      scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_ : vn::sptr<vn::graphics::Scene>{};
    control_->setRecipe(recipe);

    refreshHighlights();
    emitSelectionChange(pending);
}

inline void ModelRenderView::onModelChanged()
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
    if (edge_scene_ != nullptr) {
        edge_scene_->setRoot(vn::sptr<vn::graphics::Node>{});
    }
    scene_.clear();
    buildScene();
    control_->renderFrame();
}

inline void ModelRenderView::activate()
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

inline void ModelRenderView::deactivate()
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
 * @return A new view (caller owns it), or null when @p document is not a ModelDocument.
 */
inline std::unique_ptr<vn::appfw::gui::DocumentView> createRenderView(vn::appfw::Document& document)
{
    auto* model = dynamic_cast<ModelDocument*>(&document);
    if (model == nullptr) {
        return nullptr;
    }
    return std::make_unique<ModelRenderView>(*model);
}

} // namespace meshstudio

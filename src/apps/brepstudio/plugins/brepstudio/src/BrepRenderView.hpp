#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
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
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/brep/Edit.hpp>

#include "BrepDocument.hpp"
#include "BrepElements.hpp"
#include "BrepHighlight.hpp"
#include "BrepPickTool.hpp"
#include "BrepScene.hpp"

namespace brepstudio
{

/**
 * @brief One `brep` document's 3D view: assembly scene, face/edge selection, highlight and camera framing.
 *
 * @details
 * - One document has one view with its own `RenderControl`/`SceneView`. `BrepScene` builds the split opaque-face and
 *   transparent-edge scene from the document's paired projection; `BrepSelection` owns the active pick kind,
 *   selected node and node-qualified source element addresses; `BrepHighlight` applies material switches/overlays.
 * - Picking resolves through `BrepDisplayMap` to `BrepElementAddress { node, part, body, kind, ElementId }`. The same
 *   shared part definition under two instance nodes therefore selects independently, while an edit of one definition
 *   affects both placements.
 * - After a document edit the view applies the document's `lastElementTransition()` (`ElementMap`) and then drops
 *   addresses no longer present/visible in the new source revision; undo/redo/reload reconcile by `ElementId` alone.
 *   Selection and visibility stay view state and never enter the document.
 * - Active pick kind: Part selects model nodes; Face/Edge pick through the generic triangle/line queries on the main
 *   and edge scenes. Keys 1/2/3 switch kinds and Ctrl+A selects every visible element of the active element kind.
 */
class BrepRenderView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /**
     * @brief Builds one document's view with its own render control.
     *
     * @param document Document to present; outlives the view.
     */
    explicit BrepRenderView(BrepDocument& document)
      : DocumentView(document, new QWidget())
      , document_(&document)
      , pick_tool_(std::make_unique<BrepPickTool>(
          [this](const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event) {
              handlePick(context, event);
          },
          [this](const vn::windowing::KeyEvent& event) { return handleKey(event); }))
    {
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());

        vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
        recipe.stats_overlay                  = true;
        (void)control_->setRecipe(recipe);

        content_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onContentChanged(); });
    }

    ~BrepRenderView() override
    {
        highlight_.clearScene();
        if (view_ != nullptr) {
            view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
            view_->deactivateTool();
        }
    }

  public:
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    void activate() override
    {
        if (view_ == nullptr) {
            buildScene();
        }
        if (view_ == nullptr) {
            return;
        }
        control_->init();
        if (!fitted_) {
            control_->fitToScreen();
            fitted_ = true;
        }
        control_->renderFrame();
    }

    void deactivate() override
    {
        if (view_ != nullptr) {
            view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
        }
    }

    vn::appfw::gui::Viewer* viewer() const override
    {
        return control_->viewer();
    }

    void requestFrame() override
    {
        control_->requestFrame();
    }

    /**
     * @brief Returns this view's render control.
     *
     * @return The control; its lifetime equals this view's.
     */
    vn::appfw::gui::RenderControl* renderControl() const
    {
        return control_;
    }

  public:
    /// @return Selected model node index, or no value when no node is selected.
    std::optional<std::uint32_t> selectedNode() const
    {
        return selection_.selectedNode();
    }

    /// @return Active pick kind (Part, Face or Edge).
    PickKind activePickKind() const noexcept
    {
        return selection_.activeKind();
    }

    /**
     * @brief Switches the active pick kind and applies point/element domain rules.
     *
     * @param kind New active pick kind.
     */
    void setActivePickKind(PickKind kind)
    {
        applySelectionChange(selection_.setActiveKind(kind));
    }

    /// @return Headless view selection state (active kind, node and element addresses).
    const BrepSelection& elementSelection() const noexcept
    {
        return selection_;
    }

    /// @return Current scene display map (placements and source element addresses).
    const BrepDisplayMap& elementDisplayMap() const noexcept
    {
        return scene_.displayMap();
    }

    /**
     * @brief Selects or toggles one element address when it has a visible placement.
     *
     * @param address  Element address.
     * @param additive true to toggle, false to replace that kind's selection.
     */
    void selectElement(const BrepElementAddress& address, bool additive = true)
    {
        if (!elementHasVisiblePlacement(address)) {
            return;
        }
        applySelectionChange(selection_.selectElement(address, additive));
    }

    /// Clears face and edge element selection; node selection is untouched.
    void clearElementSelection()
    {
        applySelectionChange(selection_.clearElementSelection());
    }

    /// Ctrl+A: selects every visible element of the active face/edge kind.
    void selectAllVisibleElements()
    {
        const std::optional<ElementKind> kind = elementKindOf(selection_.activeKind());
        if (!kind.has_value() || scene_.displayMap().empty()) {
            return;
        }
        const SelectionChange change =
          selection_.selectAllVisible(*kind, scene_.displayMap(),
                                      [this](const std::uint32_t placement) { return placementIsVisible(placement); });
        applySelectionChange(change);
    }

    /// Fires when the active pick kind changes.
    vn::Signal<BrepRenderView&> activePickKindChanged;

    /// Fires when element selection or the scene's element mapping changes.
    vn::Signal<BrepRenderView&> elementSelectionChanged;

    /**
     * @brief Selects one model node and highlights every leaf under it.
     *
     * @param index Model node index; an out-of-range index clears the selection.
     */
    void selectNode(std::uint32_t index)
    {
        applySelectionChange(selection_.selectNode(scene_.hasNode(index) ? std::optional<std::uint32_t>(index)
                                                                         : std::nullopt));
    }

    /// Clears every selection domain (node and elements); the active pick kind is kept.
    void clearSelection()
    {
        applySelectionChange(selection_.clearAll());
    }

    /// @return Number of model node slots in the current scene build (0 before first activation).
    std::uint32_t nodeCount() const
    {
        return static_cast<std::uint32_t>(scene_.nodeCount());
    }

    /**
     * @brief Reports whether a model node's own visibility flag is set.
     *
     * @param index Model node index.
     * @return true when no own hidden flag hides the node; ancestors are not considered here.
     */
    bool isNodeVisible(std::uint32_t index) const
    {
        return !hidden_.contains(index);
    }

    /**
     * @brief Hides or shows one model node's scene subtree.
     *
     * @param index   Model node index.
     * @param visible false hides the node and everything under it.
     */
    void setNodeVisible(std::uint32_t index, bool visible)
    {
        if (!scene_.hasNode(index)) {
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
          selection_.pruneHidden(scene_.displayMap(),
                                 [this](const std::uint32_t placement) { return placementIsVisible(placement); });
        refreshHighlights();
        if (change.elements) {
            elementSelectionChanged.trigger(*this);
        }
        if (control_ != nullptr) {
            control_->renderFrame();
        }
    }

    /**
     * @brief Frames one model node's world bounding box in the camera.
     *
     * @param index Model node index.
     * @return true when the node has a scene node and the camera accepted its box.
     */
    bool frameNode(std::uint32_t index)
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

    /// Fires when the selected model node changes (selection, clear or rebuild drop).
    vn::Signal<BrepRenderView&> selectionChanged;

  private:
    bool placementIsVisible(std::uint32_t placement_index) const
    {
        const std::span<const BrepDisplayPlacement> placements = scene_.displayMap().placements();
        if (placement_index >= placements.size() || placements[placement_index].geometry == nullptr) {
            return false;
        }
        const BrepDisplayPlacement& placement = placements[placement_index];
        const vn::graphics::Scene* scene = placement.kind == ElementKind::Edge && scene_.splitEdgeScene() &&
                                             edge_scene_ != nullptr
                                             ? edge_scene_.get()
                                             : (view_ != nullptr ? view_->scene().get() : nullptr);
        return scene != nullptr && brepPlacementVisible(placement.geometry.get(), *scene);
    }

    bool elementHasVisiblePlacement(const BrepElementAddress& address) const
    {
        if (scene_.displayMap().empty()) {
            return false;
        }
        const std::vector<std::uint32_t> placement_ids = scene_.displayMap().placementsOf(address);
        return std::any_of(placement_ids.begin(), placement_ids.end(),
                           [this](const std::uint32_t placement) { return placementIsVisible(placement); });
    }

    bool addressAlive(const BrepElementAddress& address) const
    {
        const vn::rptr<const vn::brep::Assembly> assembly = document_ != nullptr ? document_->assembly() : nullptr;
        const vn::rptr<const vn::brep::TessellatedAssembly> display = document_ != nullptr ? document_->display() : nullptr;
        if (assembly == nullptr || display == nullptr || display->model == nullptr || display->topology == nullptr) {
            return false;
        }
        if (address.node >= display->topology->nodeParts().size() ||
            display->topology->nodeParts()[address.node] != static_cast<std::int32_t>(address.part)) {
            return false;
        }
        if (address.part >= assembly->parts().size()) {
            return false;
        }
        const vn::sptr<const vn::brep::Part>& part = assembly->parts()[address.part];
        if (part == nullptr || address.body >= part->bodies().size()) {
            return false;
        }
        const vn::sptr<const vn::brep::Body>& body = part->bodies()[address.body];
        if (body == nullptr) {
            return false;
        }
        const bool present = address.kind == ElementKind::Face ? body->topology().faceOrdinal(address.element).has_value()
                                                               : body->topology().edgeOrdinal(address.element).has_value();
        return present && elementHasVisiblePlacement(address);
    }

    static void addLighting(vn::graphics::Scene& scene)
    {
        if (!scene.hasLights()) {
            scene.addLighting(vn::graphics::LightRig::studio().castShadow());
        }
    }

    void emitSelectionChange(const SelectionChange& change)
    {
        if (change.node) {
            selectionChanged.trigger(*this);
        }
        if (change.active_kind) {
            activePickKindChanged.trigger(*this);
        }
        if (change.elements) {
            elementSelectionChanged.trigger(*this);
        }
    }

    void applySelectionChange(const SelectionChange& change, const bool render_frame = true)
    {
        if (!change.any()) {
            return;
        }
        const bool visual = change.node || change.elements;
        if (visual) {
            refreshHighlights();
        }
        emitSelectionChange(change);
        if (render_frame && visual && control_ != nullptr) {
            control_->renderFrame();
        }
    }

    void refreshHighlights()
    {
        BrepHighlightContext context;
        context.selection         = &selection_;
        context.display_map       = &scene_.displayMap();
        context.face_nodes        = scene_.faceNodes();
        context.edge_nodes        = scene_.edgeNodes();
        context.model_nodes       = &scene_.modelNodes();
        context.edge_scene_active = scene_.splitEdgeScene();
        context.placement_visible = [this](const std::uint32_t placement) { return placementIsVisible(placement); };
        highlight_.apply(context);
    }

    void buildScene()
    {
        if (control_ == nullptr) {
            return;
        }
        view_ = control_->view();
        if (view_ == nullptr) {
            return;
        }

        highlight_.clearScene();
        const vn::sptr<const vn::brep::Assembly> assembly =
          document_ != nullptr ? document_->sharedAssembly() : vn::sptr<const vn::brep::Assembly>{};
        const vn::sptr<const vn::brep::TessellatedAssembly> display =
          document_ != nullptr ? document_->sharedDisplay() : vn::sptr<const vn::brep::TessellatedAssembly>{};
        scene_.clear();
        if (assembly == nullptr || display == nullptr) {
            if (auto scene = view_->scene()) {
                scene->setRoot(vn::sptr<vn::graphics::Node>{});
            }
            if (edge_scene_ != nullptr) {
                edge_scene_->setRoot(vn::sptr<vn::graphics::Node>{});
            }
            const SelectionChange change = selection_.clearAll();
            emitSelectionChange(change);
            return;
        }

        scene_.build(assembly, display);
        if (!scene_.hasRoots()) {
            if (auto scene = view_->scene()) {
                scene->setRoot(vn::sptr<vn::graphics::Node>{});
            }
            if (edge_scene_ != nullptr) {
                edge_scene_->setRoot(vn::sptr<vn::graphics::Node>{});
            }
            const SelectionChange change = selection_.clearAll();
            emitSelectionChange(change);
            return;
        }

        view_->activateTool(pick_tool_.get());

        auto main_scene = view_->scene();
        main_scene->setName(document_ != nullptr ? document_->title() : vn::String());
        main_scene->setRoot(scene_.mainRoot());
        addLighting(*main_scene);

        if (scene_.splitEdgeScene()) {
            if (edge_scene_ == nullptr) {
                edge_scene_ = vn::make_shared<vn::graphics::Scene>();
            }
            edge_scene_->setName(document_ != nullptr ? document_->title() : vn::String());
            edge_scene_->setRoot(scene_.edgeRoot());
            if (!edge_scene_->hasLights()) {
                edge_scene_->addLighting(vn::graphics::LightRig::studio());
            }
        }
        else if (edge_scene_ != nullptr) {
            edge_scene_->clear();
        }

        for (const std::uint32_t index : hidden_) {
            if (scene_.hasNode(index)) {
                scene_.setNodeVisible(index, false);
            }
        }

        SelectionChange pending;
        if (!opening_kind_applied_) {
            opening_kind_applied_ = true;
            if (!scene_.displayMap().empty()) {
                pending |= selection_.setActiveKind(PickKind::Face);
            }
        }

        const vn::brep::ElementMap* transition_map = nullptr;
        std::uint32_t transition_part = 0u;
        std::uint32_t transition_body = 0u;
        if (document_ != nullptr && document_->lastElementTransition().has_value()) {
            const BrepDocument::ElementTransition& transition = *document_->lastElementTransition();
            transition_map  = &transition.elements;
            transition_part = transition.part;
            transition_body = transition.body;
        }
        pending |= selection_.retarget(transition_map, transition_part, transition_body,
                                       [this](const BrepElementAddress& address) { return addressAlive(address); });
        if (const auto node = selection_.selectedNode(); node.has_value() && !scene_.hasNode(*node)) {
            pending |= selection_.clearNodeSelection();
        }

        vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
        recipe.stats_overlay                  = true;
        recipe.transparent =
          scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_ : vn::sptr<vn::graphics::Scene>{};
        (void)control_->setRecipe(recipe);

        refreshHighlights();
        emitSelectionChange(pending);
    }

    void onContentChanged()
    {
        if (view_ != nullptr) {
            view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
            if (auto scene = view_->scene()) {
                scene->setRoot(vn::sptr<vn::graphics::Node>{});
            }
            if (edge_scene_ != nullptr) {
                edge_scene_->setRoot(vn::sptr<vn::graphics::Node>{});
            }
        }
        highlight_.clearScene();
        scene_.clear();
        if (view_ == nullptr) {
            return;
        }
        buildScene();
        control_->renderFrame();
    }

    static std::uint32_t pickMask() noexcept
    {
        return vn::graphics::kAllLayers & ~BrepHighlight::kOverlayLayer;
    }

    void clearElementKind(ElementKind kind)
    {
        SelectionChange change = selection_.clearNodeSelection();
        change |= selection_.clearElementSelection(kind);
        applySelectionChange(change);
    }

    void handlePick(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)
    {
        if (view_ == nullptr || control_ == nullptr) {
            return;
        }
        const bool     additive = vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control);
        const PickKind kind     = selection_.activeKind();

        if (const std::optional<ElementKind> element_kind = elementKindOf(kind);
            element_kind.has_value() && !scene_.displayMap().empty()) {
            std::optional<BrepElementAddress> address;
            if (*element_kind == ElementKind::Face) {
                const vn::graphics::RayIntersectionResult hit = context.picker().pick(event.x, event.y, pickMask());
                if (hit.hit && hit.geometry != nullptr &&
                    hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
                    address = scene_.displayMap().resolve(hit.geometry.get(), hit.primitiveIndex, hit.triangleIndex);
                }
            }
            else if (vn::graphics::Scene* edge_scene =
                       scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_.get() : view_->scene().get();
                     edge_scene != nullptr) {
                const vn::graphics::Picker picker(context.camera(), edge_scene, context.pixelExtent(),
                                                  context.presentedCamera());
                const vn::graphics::LineIntersectionResult hit =
                  picker.pickLine(event.x, event.y, 6.0, pickMask());
                if (hit.hit && hit.geometry != nullptr) {
                    address = scene_.displayMap().resolve(hit.geometry.get(), hit.primitiveIndex, hit.segmentIndex);
                }
            }
            if (address.has_value() && address->kind == *element_kind) {
                selectElement(*address, additive);
            }
            else {
                clearElementKind(*element_kind);
            }
            return;
        }

        const vn::graphics::RayIntersectionResult hit = context.picker().pick(event.x, event.y, pickMask());
        if (!hit.hit || hit.geometry == nullptr) {
            applySelectionChange(selection_.selectNode(std::nullopt));
            return;
        }
        const BrepDisplayPlacement* const placement = scene_.displayMap().placementOf(hit.geometry.get());
        if (placement == nullptr) {
            applySelectionChange(selection_.selectNode(std::nullopt));
            return;
        }
        applySelectionChange(selection_.selectNode(placement->node));
    }

    bool handleKey(const vn::windowing::KeyEvent& event)
    {
        if (!event.pressed || event.repeat) {
            return false;
        }
        if (event.code == vn::windowing::KeyCode::A &&
            vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control)) {
            selectAllVisibleElements();
            return true;
        }
        if (event.modifiers != vn::windowing::ModifierKey::None) {
            return false;
        }
        switch (event.code) {
        case vn::windowing::KeyCode::D1:
        case vn::windowing::KeyCode::Numpad1:
            setActivePickKind(PickKind::Part);
            return true;
        case vn::windowing::KeyCode::D2:
        case vn::windowing::KeyCode::Numpad2:
            setActivePickKind(PickKind::Face);
            return true;
        case vn::windowing::KeyCode::D3:
        case vn::windowing::KeyCode::Numpad3:
            setActivePickKind(PickKind::Edge);
            return true;
        default: return false;
        }
    }

  private:
    BrepDocument*                                              document_ = nullptr;
    vn::appfw::gui::RenderControl*                             control_ = nullptr;
    std::unique_ptr<BrepPickTool>                              pick_tool_;
    vn::Connection                                             content_connection_;
    vn::sptr<vn::graphics::SceneView>                          view_;
    vn::sptr<vn::graphics::Scene>                              edge_scene_;
    BrepScene                                                  scene_;
    BrepSelection                                              selection_;
    BrepHighlight                                              highlight_;
    std::unordered_set<std::uint32_t>                          hidden_;
    bool                                                       fitted_{ false };
    bool                                                       opening_kind_applied_{ false };
};

/**
 * @brief View factory registered for the `brep` document type.
 *
 * @param document Document to present.
 * @return A new view, or null when @p document is not a `BrepDocument`.
 */
inline std::unique_ptr<vn::appfw::gui::DocumentView> createBrepRenderView(vn::appfw::Document& document)
{
    auto* brep_document = dynamic_cast<BrepDocument*>(&document);
    if (brep_document == nullptr) {
        return nullptr;
    }
    return std::make_unique<BrepRenderView>(*brep_document);
}

} // namespace brepstudio

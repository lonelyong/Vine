#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QString>
#include <QWidget>

#include <QVBoxLayout>

#include <vine/Ptr.hpp>
#include <vine/Signal.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/logging/Log.hpp>

#include "BrepDisplayDiagnostics.hpp"
#include "BrepDisplayMode.hpp"
#include "BrepDocument.hpp"
#include "BrepHighlight.hpp"
#include "BrepPickTool.hpp"
#include "BrepScene.hpp"
#include "BrepSelection.hpp"

namespace brepstudio
{

/**
 * @brief One `brep` document's 3D view: assembly scene, selection, highlight and camera framing.
 *
 * @details
 * - One document has one view with its own `RenderControl`/`SceneView`. `BrepScene` builds the split opaque-face and
 *   transparent-edge scene from the document's paired projection; `BrepSelection` owns the active selection domain,
 *   the occurrence and placed-body sets and per-kind elements of occurrence-qualified `ElementAddress` values;
 *   `BrepHighlight` applies occurrence/element material switches and overlays.
 * - Picking resolves through `BrepDisplayMap` to
 *   `ElementAddress { owner: PlacedBody { occurrence, part, body }, kind, ElementId }`. The same shared part
 *   definition under two occurrence paths therefore selects independently, while an edit of one definition affects
 *   both placements.
 * - Selection modes are explicit: click replaces, Shift+click adds, Ctrl+click toggles, Ctrl+Shift+click removes.
 *   Clicking empty space with Replace clears the active domain only; modified empty clicks are no-ops. Keys 1-4 switch
 *   the active selection domain through the ordered option table (`part`/`face`/`edge`/`body`), Ctrl+A selects every
 *   visible item of the active domain and Escape clears all selection. The view exposes that ordered table and the
 *   active-domain contract through the framework `gui::SelectionDomains` ability; internal `Vertex`/`Shell` domains
 *   stay unoffered and report an empty ability id. `gui::SelectionSummary` reports the active domain's localized
 *   selection summary for the status bar (empty when nothing is selected or the active domain is unoffered).
 * - After a document edit the view applies the document's `lastElementTransition()` (`ElementMap`), drops addresses
 *   no longer present or visible in the new revision, and prunes hidden occurrence/element selections. Undo/redo/reload
 *   reconcile by source identity alone. Selection and visibility stay view state and never enter the document.
 * - The view also owns one temporary `BrepDisplayMode` (`Edge`, `Face`/`TopoDS_Face`, or the default `EdgeAndFace`)
 *   that hides the unused face or edge scene root without rebuilding the scene or document; hidden-kind placements
 *   are neither pickable nor kept selected, and every rebuild re-applies the mode.
 */
class BrepRenderView final : public vn::appfw::gui::DocumentView,
                             public vn::appfw::gui::View3D,
                             public vn::appfw::gui::SelectionDomains,
                             public vn::appfw::gui::SelectionSummary {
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
        for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
            selection_domain_options_.push_back(vn::appfw::gui::SelectionDomainOption{
              vn::String(spec.id), optionLabelForDomain(spec.domain), vn::appfw::gui::Icon(vn::String(spec.icon)) });
        }

        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());

        applyViewerRecipe({});

        content_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onContentChanged(); });
    }

    ~BrepRenderView() override
    {
        clearHighlight();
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
        VN_LOGI("brepstudio: activating view for '{}'",
                (document_ != nullptr ? document_->title() : vn::String()).as_std_str());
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
            if (const vn::sptr<vn::graphics::Camera> camera = view_->camera(); camera != nullptr) {
                const vn::math::Vec3d eye    = camera->eye();
                const vn::math::Vec3d target = camera->target();
                VN_LOGI("brepstudio: view fitted: eye ({}, {}, {}), target ({}, {}, {}), near {}, far {}", eye.x, eye.y,
                        eye.z, target.x, target.y, target.z, camera->nearPlane(), camera->farPlane());
            }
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
    /// @return Selected occurrence paths in ascending path order.
    std::span<const vn::brep::OccurrencePath> selectedOccurrences() const noexcept
    {
        return selection_.selectedOccurrences();
    }

    /// @return Active typed selection domain (Occurrence, Vertex, Edge, Face, Shell or Body).
    SelectionDomain activeDomain() const noexcept
    {
        return selection_.activeDomain();
    }

    /**
     * @brief Switches the active typed selection domain and applies domain-exclusivity rules.
     *
     * @param domain New active selection domain.
     */
    void setActiveDomain(SelectionDomain domain)
    {
        applySelectionChange(selection_.setActiveDomain(domain));
    }

    /**
     * @brief Returns this view's ordered offered selection-domain options (borrowed for the view's lifetime).
     *
     * @return The ordered option table `part`/`face`/`edge`/`body`.
     */
    std::span<const vn::appfw::gui::SelectionDomainOption> selectionDomains() const override
    {
        return selection_domain_options_;
    }

    /**
     * @brief Returns the offered active selection-domain id, or empty for an unoffered internal domain.
     *
     * @return `part`/`face`/`edge`/`body`, or empty when the active domain is `Vertex`/`Shell`.
     */
    vn::String activeSelectionDomain() const override
    {
        return optionIdForDomain(selection_.activeDomain());
    }

    /**
     * @brief Switches to one offered selection domain by its stable option id.
     *
     * @param id Offered option id (`part`, `face`, `edge`, `body`).
     * @return true when @p id is offered and active; false for an empty/unknown/internal id.
     */
    bool setActiveSelectionDomain(const vn::String& id) override
    {
        const std::optional<SelectionDomain> domain = domainForOptionId(id);
        if (!domain.has_value()) {
            return false;
        }
        setActiveDomain(*domain);
        return true;
    }

    /**
     * @brief Returns the active domain's localized selection summary for the status bar.
     *
     * @details
     * - A single selected occurrence reads as its model-node name; multi-item and element sets read as
     *   `<count> <noun>` (for example `3 faces`), with the count-and-noun wording owned by the translation template.
     * - Empty when nothing is selected in the active domain, the active domain is an unoffered internal domain, or
     *   no document is attached.
     *
     * @return Translated display summary, or an empty string.
     */
    vn::String selectionSummary() const override
    {
        if (document_ == nullptr) {
            return {};
        }
        switch (selection_.activeDomain()) {
        case SelectionDomain::Occurrence: {
            const std::span<const vn::brep::OccurrencePath> occurrences = selection_.selectedOccurrences();
            if (occurrences.empty()) {
                return {};
            }
            if (occurrences.size() == 1u) {
                const vn::brep::AssemblyTopology* topology = displayTopology();
                const vn::models::Model*          model    = document_->model();
                if (topology != nullptr && model != nullptr) {
                    const std::optional<std::uint32_t> model_node = topology->nodeIndex(occurrences.front());
                    if (model_node.has_value() && *model_node < model->nodes().size()) {
                        const vn::String& name = model->nodes()[*model_node].name;
                        return name.empty() ? vn::appfw::translate("brepstudio", "(unnamed)") : name;
                    }
                }
                return {};
            }
            return selectionCountText(occurrences.size(), vn::appfw::translate("brepstudio", "%1 part"),
                                      vn::appfw::translate("brepstudio", "%1 parts"));
        }
        case SelectionDomain::Body:
            return selectionCountText(selection_.bodyCount(), vn::appfw::translate("brepstudio", "%1 body"),
                                      vn::appfw::translate("brepstudio", "%1 bodies"));
        case SelectionDomain::Face:
            return selectionCountText(selection_.count(ElementKind::Face),
                                      vn::appfw::translate("brepstudio", "%1 face"),
                                      vn::appfw::translate("brepstudio", "%1 faces"));
        case SelectionDomain::Edge:
            return selectionCountText(selection_.count(ElementKind::Edge),
                                      vn::appfw::translate("brepstudio", "%1 edge"),
                                      vn::appfw::translate("brepstudio", "%1 edges"));
        case SelectionDomain::Vertex:
        case SelectionDomain::Shell:
            return {};
        }
        return {};
    }

    /// @return Headless view selection state (active domain, occurrence/body sets and element sets).
    const BrepSelection& selection() const noexcept
    {
        return selection_;
    }

    /// @return This view's current B-rep display mode (default `EdgeAndFace`).
    BrepDisplayMode displayMode() const noexcept
    {
        return display_mode_;
    }

    /**
     * @brief Switches this view's temporary B-rep display mode.
     *
     * @details
     * - `Edge` shows only edge geometry, `Face` (offered as `TopoDS_Face`) shows only faces and `EdgeAndFace` shows
     *   both. The mode switches visibility of the already-built face/edge scene roots, so no re-tessellation, document
     *   edit, undo entry or dirty change results; picking and selection follow the same visibility gate as hidden
     *   occurrences, so selected elements of the hidden kind are pruned while visible selections stay.
     * - A scene rebuild after an edit, undo/redo or reload re-applies the mode. The mode is view state only: it is
     *   never written to configuration, payload or save data, and a new view starts at `EdgeAndFace`.
     *
     * @param mode New display mode.
     */
    void setDisplayMode(BrepDisplayMode mode)
    {
        if (display_mode_ == mode) {
            return;
        }
        display_mode_ = mode;
        scene_.setDisplayMode(display_mode_);
        const SelectionChange change = pruneSelectionVisibility();
        // The visible placement set changed even when no selection was pruned, so refresh highlights before
        // announcing the selection change, matching applySelectionChange()'s observation order.
        refreshHighlights();
        if (change.any()) {
            emitSelectionChange(change);
        }
        displayModeChanged.trigger(*this);
        if (control_ != nullptr) {
            control_->renderFrame();
        }
    }

    /// @return Current scene display map (placements and source element addresses).
    const BrepDisplayMap& displayMap() const noexcept
    {
        return scene_.displayMap();
    }

    /**
     * @brief Selects or modifies one element address when it has a visible placement.
     *
     * @param address Element address.
     * @param mode    Selection mode; defaults to replacing that kind's set.
     */
    void selectElement(const ElementAddress& address, SelectionMode mode = SelectionMode::Replace)
    {
        if (!elementHasVisiblePlacement(address)) {
            return;
        }
        applySelectionChange(selection_.selectElement(address, mode));
    }

    /// Clears every element kind's selection; occurrence and placed-body selections are untouched.
    void clearElementSelection()
    {
        applySelectionChange(selection_.clearElementSelection());
    }

    /// Ctrl+A: selects every visible item of the active selection domain.
    void selectAllVisible()
    {
        const SelectionDomain domain = selection_.activeDomain();
        if (domain == SelectionDomain::Occurrence) {
            if (scene_.displayMap().empty()) {
                return;
            }
            const SelectionChange change = selection_.selectAllVisibleOccurrences(
              scene_.displayMap(), [this](const vn::brep::OccurrencePath& path) { return occurrenceVisible(path); });
            applySelectionChange(change);
            return;
        }
        if (domain == SelectionDomain::Body) {
            if (scene_.displayMap().empty()) {
                return;
            }
            const SelectionChange change = selection_.selectAllVisibleBodies(
              scene_.displayMap(), [this](const std::uint32_t placement) { return placementIsVisible(placement); });
            applySelectionChange(change);
            return;
        }
        const std::optional<ElementKind> kind = elementKindOf(domain);
        if (!kind.has_value() || scene_.displayMap().empty()) {
            return;
        }
        const SelectionChange change =
          selection_.selectAllVisible(*kind, scene_.displayMap(),
                                      [this](const std::uint32_t placement) { return placementIsVisible(placement); });
        applySelectionChange(change);
    }

    /// Fires once after any selection fact changes (active domain, occurrence, placed-body or element set).
    vn::Signal<BrepRenderView&> selectionChanged;

    /// Fires once after this view's display mode changes; a same-mode set raises no event.
    vn::Signal<BrepRenderView&> displayModeChanged;

    /**
     * @brief Selects or modifies one source occurrence path when it is visible in the projected scene.
     *
     * @param path Occurrence path from the source root.
     * @param mode Selection mode; defaults to replacing the occurrence set.
     */
    void selectOccurrence(const vn::brep::OccurrencePath& path, SelectionMode mode = SelectionMode::Replace)
    {
        if (!occurrenceVisible(path)) {
            return;
        }
        applySelectionChange(selection_.selectOccurrence(path, mode));
    }

    /// Clears the occurrence selection; placed-body and element selections are untouched.
    void clearOccurrenceSelection()
    {
        applySelectionChange(selection_.clearOccurrenceSelection());
    }

    /**
     * @brief Selects or modifies one placed body when it has a visible placement.
     *
     * @param body Placed body identity selected by the body domain.
     * @param mode Selection mode; defaults to replacing the body set.
     */
    void selectBody(const PlacedBody& body, SelectionMode mode = SelectionMode::Replace)
    {
        if (!bodyHasVisiblePlacement(body)) {
            return;
        }
        applySelectionChange(selection_.selectBody(body, mode));
    }

    /// Clears the placed-body selection; occurrence and element selections are untouched.
    void clearBodySelection()
    {
        applySelectionChange(selection_.clearBodySelection());
    }

    /// Clears every selection domain (occurrences, bodies and elements); the active domain is kept.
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
     * @brief Reports whether one source occurrence's own visibility flag is set.
     *
     * @param path Occurrence path from the source root.
     * @return true when no own hidden flag hides the occurrence; ancestors are not considered here.
     */
    bool isNodeVisible(const vn::brep::OccurrencePath& path) const
    {
        return !hidden_.contains(path);
    }

    /**
     * @brief Returns every occurrence path whose own visibility flag is hidden.
     *
     * @return Hidden occurrence paths in ascending path order.
     */
    std::vector<vn::brep::OccurrencePath> hiddenOccurrences() const
    {
        std::vector<vn::brep::OccurrencePath> paths(hidden_.begin(), hidden_.end());
        std::sort(paths.begin(), paths.end());
        return paths;
    }

    /**
     * @brief Reports whether one occurrence is effectively visible in the current projected scene.
     *
     * @param path Occurrence path from the source root.
     * @return true when the path is projected, visible and has no hidden ancestor occurrence.
     */
    bool isOccurrenceVisible(const vn::brep::OccurrencePath& path) const
    {
        return occurrenceVisible(path);
    }

    /**
     * @brief Hides or shows one source occurrence's projected scene subtree.
     *
     * @param path    Occurrence path from the source root.
     * @param visible false hides the occurrence and everything under it.
     */
    void setNodeVisible(const vn::brep::OccurrencePath& path, bool visible)
    {
        const std::optional<std::uint32_t> node = projectedNodeIndex(path);
        if (!node.has_value()) {
            return;
        }
        if (visible) {
            hidden_.erase(path);
        }
        else {
            hidden_.insert(path);
        }
        // Record the view-owned flag even before the scene has been built/activated; the next scene build's
        // applyHiddenVisibility() consumes it. The scene node update is skipped only when the current build has no
        // node group for this projected path.
        if (scene_.hasNode(*node)) {
            scene_.setNodeVisible(*node, visible);
        }
        const SelectionChange change = pruneSelectionVisibility();
        applySelectionChange(change, false);
        if (control_ != nullptr) {
            control_->renderFrame();
        }
    }

    /**
     * @brief Frames the union of visible projected occurrence bounding boxes in the camera.
     *
     * @param paths Occurrence paths to frame; absent or fully hidden paths contribute no box.
     * @return true when at least one visible projected placement produced a non-empty box and the camera accepted it.
     */
    bool frameOccurrences(std::span<const vn::brep::OccurrencePath> paths)
    {
        if (view_ == nullptr || paths.empty()) {
            return false;
        }
        vn::geom::spatial::Aabbd bounds = vn::geom::spatial::Aabbd::empty();
        for (const vn::brep::OccurrencePath& path : paths) {
            const std::optional<std::uint32_t> index = projectedNodeIndex(path);
            if (!index.has_value()) {
                continue;
            }
            bounds.expandBy(scene_.visibleBounds(*index));
        }
        if (bounds.isEmpty()) {
            return false;
        }
        VN_LOGD("brepstudio: framing {} occurrence(s): bounds {}", paths.size(), brepBoundsText(bounds));
        if (brepDisplayBoundsLookCorrupt(bounds)) {
            VN_LOGW("brepstudio: the framed bounds look corrupt (non-finite or beyond {}): {}",
                    kCorruptDisplayCoordinate, brepBoundsText(bounds));
        }
        auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
        if (manipulator == nullptr || !manipulator->fitToBox(bounds)) {
            VN_LOGW("brepstudio: the camera refused to fit the framed bounds {}", brepBoundsText(bounds));
            return false;
        }
        if (control_ != nullptr) {
            control_->renderFrame();
        }
        return true;
    }

    /**
     * @brief Frames one source occurrence's visible projected world bounding box in the camera.
     *
     * @param path Occurrence path from the source root.
     * @return true when visible geometry lies under the occurrence and the camera accepted its box.
     */
    bool frameNode(const vn::brep::OccurrencePath& path)
    {
        return frameOccurrences(std::span<const vn::brep::OccurrencePath>(&path, 1u));
    }

  private:
    const vn::brep::TessellatedAssembly* displayProjection() const noexcept
    {
        return document_ != nullptr ? document_->display() : nullptr;
    }

    const vn::brep::AssemblyTopology* displayTopology() const noexcept
    {
        const vn::brep::TessellatedAssembly* display = displayProjection();
        return display != nullptr ? display->topology.get() : nullptr;
    }

    std::optional<std::uint32_t> projectedNodeIndex(const vn::brep::OccurrencePath& path) const
    {
        const vn::brep::AssemblyTopology* topology = displayTopology();
        return topology != nullptr ? topology->nodeIndex(path) : std::nullopt;
    }

    /// The scene that draws edge leaves: the forward edge scene when split, otherwise the main scene.
    vn::graphics::Scene* edgeDrawScene() const noexcept
    {
        return scene_.splitEdgeScene() && edge_scene_ != nullptr
                 ? edge_scene_.get()
                 : (view_ != nullptr ? view_->scene().get() : nullptr);
    }

    /// The scene that draws one element kind under the current split-scene state.
    vn::graphics::Scene* placementScene(const ElementKind kind) const noexcept
    {
        return kind == ElementKind::Edge ? edgeDrawScene() : (view_ != nullptr ? view_->scene().get() : nullptr);
    }

    bool placementIsVisible(std::uint32_t placement_index) const
    {
        const std::span<const BrepDisplayPlacement> placements = scene_.displayMap().placements();
        if (placement_index >= placements.size() || placements[placement_index].geometry == nullptr) {
            return false;
        }
        const BrepDisplayPlacement& placement = placements[placement_index];
        const vn::graphics::Scene*  scene     = placementScene(placement.kind);
        return scene != nullptr && brepPlacementVisible(placement.geometry.get(), *scene);
    }

    bool occurrenceHidden(const vn::brep::OccurrencePath& path) const
    {
        if (hidden_.empty()) {
            return false;
        }
        if (hidden_.contains(vn::brep::OccurrencePath{})) {
            return true;
        }
        std::vector<vn::brep::OccurrenceId> prefix;
        prefix.reserve(path.depth());
        for (const vn::brep::OccurrenceId id : path.ids()) {
            prefix.push_back(id);
            if (hidden_.contains(vn::brep::OccurrencePath(prefix))) {
                return true;
            }
        }
        return false;
    }

    bool occurrenceVisible(const vn::brep::OccurrencePath& path) const
    {
        if (occurrenceHidden(path)) {
            return false;
        }
        const std::optional<std::uint32_t> index = projectedNodeIndex(path);
        return index.has_value() && scene_.hasVisibleNode(*index);
    }

    bool elementHasVisiblePlacement(const ElementAddress& address) const
    {
        if (scene_.displayMap().empty()) {
            return false;
        }
        return scene_.displayMap().anyPlacement(
          address, [this](const std::uint32_t placement) { return placementIsVisible(placement); });
    }

    bool bodyHasVisiblePlacement(const PlacedBody& body) const
    {
        const BrepDisplayMap& map = scene_.displayMap();
        if (map.empty()) {
            return false;
        }
        bool visible = false;
        for (const ElementKind kind : { ElementKind::Face, ElementKind::Edge }) {
            map.forEachBodyPlacement(body, kind, [&](const std::uint32_t placement, const BrepDisplayPlacement&) {
                visible = visible || placementIsVisible(placement);
            });
        }
        return visible;
    }

    bool addressExists(const ElementAddress& address) const
    {
        return scene_.displayMap().anyPlacement(address, [](const std::uint32_t) { return true; });
    }

    SelectionChange pruneSelectionVisibility()
    {
        return selection_.pruneHidden(
          scene_.displayMap(), [this](const std::uint32_t placement) { return placementIsVisible(placement); },
          [this](const vn::brep::OccurrencePath& path) { return occurrenceVisible(path); });
    }

    static void addLighting(vn::graphics::Scene& scene)
    {
        if (!scene.hasLights()) {
            scene.addLighting(vn::graphics::LightRig::studio().castShadow());
        }
    }

    static vn::String selectionCountText(std::size_t selected, const vn::String& singular_template,
                                         const vn::String& plural_template)
    {
        if (selected == 0u) {
            return {};
        }
        const vn::String& pattern = selected == 1u ? singular_template : plural_template;
        const QString     text =
          QString::fromUtf8(reinterpret_cast<const char*>(pattern.data()), static_cast<int>(pattern.size()))
            .arg(static_cast<qulonglong>(selected));
        return vn::String::fromUtf8(text.toUtf8().constData());
    }

    void updateSelectionSummary()
    {
        vn::String summary = selectionSummary();
        if (summary == selection_summary_cache_) {
            return;
        }
        selection_summary_cache_ = std::move(summary);
        vn::EventArgs args;
        selectionSummaryChanged.trigger(*this, args);
    }

    void emitSelectionChange(const SelectionChange& change)
    {
        if (change.any()) {
            selectionChanged.trigger(*this);
        }
        if (change.activeDomainChanged()) {
            vn::EventArgs args;
            activeSelectionDomainChanged.trigger(*this, args);
        }
        updateSelectionSummary();
    }

    void applySelectionChange(const SelectionChange& change, const bool render_frame = true)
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

    void refreshHighlights()
    {
        std::vector<std::uint32_t> selected_nodes;
        selected_nodes.reserve(selection_.occurrenceCount());
        for (const vn::brep::OccurrencePath& path : selection_.selectedOccurrences()) {
            const std::optional<std::uint32_t> index = projectedNodeIndex(path);
            if (index.has_value()) {
                selected_nodes.push_back(*index);
            }
        }
        BrepHighlightContext context;
        context.selection             = &selection_;
        context.display_map           = &scene_.displayMap();
        context.face_nodes            = scene_.faceNodes();
        context.edge_nodes            = scene_.edgeNodes();
        context.selected_node_indices = selected_nodes;
        context.edge_scene_active     = scene_.splitEdgeScene();
        context.face_scene            = view_ != nullptr ? view_->scene().get() : nullptr;
        context.edge_scene            = scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_.get() : nullptr;
        context.placement_visible     = [this](const std::uint32_t placement) { return placementIsVisible(placement); };
        highlight_.apply(context);
    }

    void clearHighlight()
    {
        const vn::sptr<vn::graphics::Scene> main_scene =
          view_ != nullptr ? view_->scene() : vn::sptr<vn::graphics::Scene>{};
        std::optional<vn::graphics::Scene::Edit> face_batch;
        std::optional<vn::graphics::Scene::Edit> edge_batch;
        if (main_scene != nullptr) {
            face_batch.emplace(*main_scene);
        }
        if (edge_scene_ != nullptr && edge_scene_ != main_scene) {
            edge_batch.emplace(*edge_scene_);
        }
        highlight_.clearScene();
    }

    void applyViewerRecipe(vn::sptr<vn::graphics::Scene> transparent)
    {
        vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
        recipe.gizmo_overlay                  = true;
        recipe.stats_overlay                  = true;
        recipe.view_cube_overlay              = true;
        recipe.transparent                    = std::move(transparent);
        if (!control_->setRecipe(recipe)) {
            VN_LOGW("brepstudio: the viewer refused the picture recipe");
        }
    }

    void clearSceneContent()
    {
        if (auto scene = view_->scene()) {
            scene->setRoot(vn::sptr<vn::graphics::Node>{});
        }
        if (edge_scene_ != nullptr) {
            edge_scene_->setRoot(vn::sptr<vn::graphics::Node>{});
        }
        const SelectionChange change = selection_.clearAll();
        emitSelectionChange(change);
    }

    void installScene()
    {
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

        // WHAT THE PICTURE IS BUILT FROM, LOGGED BEFORE THE RECIPE IS APPLIED: the same visible-content bounds the
        // shadow pass (BuiltinPipelineBuilder::buildShadowPass) and the first fit read. When the recipe build below
        // refuses or throws, these lines name the extent that caused it.
        const vn::geom::spatial::Aabbd main_bounds = main_scene->boundingBox();
        VN_LOGI("brepstudio: scene '{}': {} nodes, {} placements, split edge scene={}; bounds {}",
                (document_ != nullptr ? document_->title() : vn::String()).as_std_str(), scene_.nodeCount(),
                scene_.displayMap().placements().size(), scene_.splitEdgeScene() ? "yes" : "no",
                brepBoundsText(main_bounds));
        bool bounds_corrupt = brepDisplayBoundsLookCorrupt(main_bounds);
        if (scene_.splitEdgeScene() && edge_scene_ != nullptr) {
            const vn::geom::spatial::Aabbd edge_bounds = edge_scene_->boundingBox();
            VN_LOGD("brepstudio: edge scene bounds {}", brepBoundsText(edge_bounds));
            bounds_corrupt = bounds_corrupt || brepDisplayBoundsLookCorrupt(edge_bounds);
        }
        if (bounds_corrupt) {
            VN_LOGW("brepstudio: the scene bounds look corrupt (a coordinate is non-finite or beyond {}): the view fit "
                    "and the shadow camera will fail",
                    kCorruptDisplayCoordinate);
        }

        applyViewerRecipe(scene_.splitEdgeScene() && edge_scene_ != nullptr ? edge_scene_
                                                                           : vn::sptr<vn::graphics::Scene>{});
    }

    void applyHiddenVisibility()
    {
        for (const vn::brep::OccurrencePath& path : hidden_) {
            const std::optional<std::uint32_t> index = projectedNodeIndex(path);
            if (index.has_value() && scene_.hasNode(*index)) {
                scene_.setNodeVisible(*index, false);
            }
        }
    }

    void reconcileSelection()
    {
        SelectionChange pending;
        if (!opening_domain_applied_) {
            opening_domain_applied_ = true;
            if (!scene_.displayMap().empty()) {
                pending |= selection_.setActiveDomain(SelectionDomain::Face);
            }
        }

        const vn::brep::ElementMap* transition_map = nullptr;
        vn::brep::PartId            transition_part;
        vn::brep::BodyId            transition_body;
        if (document_ != nullptr && document_->lastElementTransition().has_value()) {
            const BrepDocument::ElementTransition& transition = *document_->lastElementTransition();
            transition_map  = &transition.elements;
            transition_part = transition.part;
            transition_body = transition.body;
        }
        pending |= selection_.retarget(transition_map, transition_part, transition_body,
                                       [this](const ElementAddress& address) { return addressExists(address); });
        pending |= pruneSelectionVisibility();
        refreshHighlights();
        emitSelectionChange(pending);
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

        clearHighlight();
        const vn::sptr<const vn::brep::Assembly> assembly =
          document_ != nullptr ? document_->sharedAssembly() : vn::sptr<const vn::brep::Assembly>{};
        const vn::sptr<const vn::brep::TessellatedAssembly> display =
          document_ != nullptr ? document_->sharedDisplay() : vn::sptr<const vn::brep::TessellatedAssembly>{};
        if (assembly == nullptr || display == nullptr) {
            scene_.clear();
            clearSceneContent();
            return;
        }

        scene_.build(assembly, display, display_mode_);
        if (!scene_.hasRoots()) {
            clearSceneContent();
            return;
        }

        installScene();
        applyHiddenVisibility();
        reconcileSelection();
    }

    void onContentChanged()
    {
        if (view_ != nullptr) {
            view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
        }
        if (view_ == nullptr) {
            clearHighlight();
            scene_.clear();
            updateSelectionSummary();
            return;
        }
        buildScene();
        control_->renderFrame();
    }

    static std::uint32_t pickMask() noexcept
    {
        return vn::graphics::kAllLayers & ~BrepHighlight::kOverlayLayer;
    }

    static constexpr double kEdgePickTolerancePixels = 6.0;

    /// One hit's placement with the ray distance used to choose between the face and edge scenes.
    struct PickedPlacement
    {
        const BrepDisplayPlacement* placement{ nullptr };
        double                      distance{ std::numeric_limits<double>::max() };
    };

    vn::graphics::LineIntersectionResult pickEdgeLine(const vn::graphics::ToolContext& context,
                                                      const vn::windowing::MouseEvent& event) const
    {
        vn::graphics::Scene* const edge_scene = edgeDrawScene();
        if (edge_scene == nullptr) {
            return {};
        }
        const vn::graphics::Picker picker(context.camera(), edge_scene, context.pixelExtent(),
                                          context.presentedCamera());
        return picker.pickLine(event.x, event.y, kEdgePickTolerancePixels, pickMask());
    }

    /**
     * @brief Picks the placement (face or edge) under the pointer from the scenes the current display mode draws.
     *
     * @details
     * - A face hit wins a tie; when the face scene is hidden (Edge mode) or the pointer is over a silhouette edge
     *   outside the drawn faces, the edge scene still supplies the nearest line hit. Occurrence and body picking
     *   both go through this one helper, so they obey the same display-mode visibility as element picking.
     */
    PickedPlacement pickVisiblePlacement(const vn::graphics::ToolContext& context,
                                         const vn::windowing::MouseEvent& event) const
    {
        PickedPlacement picked;
        const BrepDisplayMap& map = scene_.displayMap();
        if (map.empty()) {
            return picked;
        }
        const vn::graphics::RayIntersectionResult face_hit = context.picker().pick(event.x, event.y, pickMask());
        if (face_hit.hit && face_hit.geometry != nullptr) {
            if (const BrepDisplayPlacement* const placement = map.placementOf(face_hit.geometry.get());
                placement != nullptr) {
                picked = PickedPlacement{ placement, face_hit.distance };
            }
        }
        const vn::graphics::LineIntersectionResult edge_hit = pickEdgeLine(context, event);
        if (edge_hit.hit && edge_hit.geometry != nullptr && edge_hit.distance < picked.distance) {
            if (const BrepDisplayPlacement* const placement = map.placementOf(edge_hit.geometry.get());
                placement != nullptr) {
                picked = PickedPlacement{ placement, edge_hit.distance };
            }
        }
        return picked;
    }

    void pickBody(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event,
                  const SelectionMode mode)
    {
        const PickedPlacement picked = pickVisiblePlacement(context, event);
        if (picked.placement != nullptr && picked.placement->owner.part.isValid() &&
            picked.placement->owner.body.isValid()) {
            selectBody(picked.placement->owner, mode);
            return;
        }
        if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearBodySelection());
        }
    }

    void pickElement(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event,
                     const SelectionMode mode, const ElementKind kind)
    {
        std::optional<ElementAddress> address;
        const BrepDisplayMap&         map = scene_.displayMap();
        if (!map.empty()) {
            if (kind == ElementKind::Face) {
                const vn::graphics::RayIntersectionResult hit =
                  context.picker().pick(event.x, event.y, pickMask());
                if (hit.hit && hit.geometry != nullptr &&
                    hit.triangleIndex != std::numeric_limits<std::size_t>::max()) {
                    address = map.resolve(hit.geometry.get(), hit.primitiveIndex, hit.triangleIndex);
                }
            }
            else if (kind == ElementKind::Edge) {
                const vn::graphics::LineIntersectionResult hit = pickEdgeLine(context, event);
                if (hit.hit && hit.geometry != nullptr) {
                    address = map.resolve(hit.geometry.get(), hit.primitiveIndex, hit.segmentIndex);
                }
            }
        }
        if (address.has_value() && address->kind == kind) {
            selectElement(*address, mode);
        }
        else if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearElementSelection(kind));
        }
    }

    void pickOccurrence(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event,
                        const SelectionMode mode)
    {
        const PickedPlacement              picked = pickVisiblePlacement(context, event);
        const vn::brep::AssemblyTopology* topology = displayTopology();
        if (picked.placement != nullptr && topology != nullptr) {
            const std::span<const vn::brep::AssemblyNodeRecord> node_records = topology->nodeRecords();
            if (picked.placement->node < node_records.size()) {
                const vn::brep::OccurrencePath& path = node_records[picked.placement->node].path;
                if (occurrenceVisible(path)) {
                    applySelectionChange(selection_.selectOccurrence(path, mode));
                    return;
                }
            }
        }
        if (mode == SelectionMode::Replace) {
            applySelectionChange(selection_.clearOccurrenceSelection());
        }
    }

    void handlePick(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)
    {
        if (view_ == nullptr || control_ == nullptr) {
            return;
        }
        const SelectionMode   mode   = vn::appfw::selectionModeFor(event.modifiers);
        const SelectionDomain domain = selection_.activeDomain();

        if (domain == SelectionDomain::Body) {
            pickBody(context, event, mode);
            return;
        }
        if (const std::optional<ElementKind> element_kind = elementKindOf(domain); element_kind.has_value()) {
            pickElement(context, event, mode, *element_kind);
            return;
        }
        pickOccurrence(context, event, mode);
    }

    bool handleKey(const vn::windowing::KeyEvent& event)
    {
        if (!event.pressed || event.repeat) {
            return false;
        }
        if (event.code == vn::windowing::KeyCode::A &&
            vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control)) {
            selectAllVisible();
            return true;
        }
        if (event.modifiers != vn::windowing::ModifierKey::None) {
            return false;
        }
        if (event.code == vn::windowing::KeyCode::Escape) {
            clearSelection();
            return true;
        }
        const int option_index = digitOptionIndex(event.code);
        if (option_index < 0) {
            return false;
        }
        if (static_cast<std::size_t>(option_index) >= selection_domain_options_.size()) {
            return false;
        }
        return setActiveSelectionDomain(selection_domain_options_[static_cast<std::size_t>(option_index)].id);
    }

  private:
    static int digitOptionIndex(const vn::windowing::KeyCode code) noexcept
    {
        const int value = static_cast<int>(code);
        if (value >= static_cast<int>(vn::windowing::KeyCode::D1) &&
            value <= static_cast<int>(vn::windowing::KeyCode::D9)) {
            return value - static_cast<int>(vn::windowing::KeyCode::D1);
        }
        if (value >= static_cast<int>(vn::windowing::KeyCode::Numpad1) &&
            value <= static_cast<int>(vn::windowing::KeyCode::Numpad9)) {
            return value - static_cast<int>(vn::windowing::KeyCode::Numpad1);
        }
        return -1;
    }

    /// One offered selection domain: its stable option id, the product domain it activates and its picker icon.
    struct SelectionDomainSpec
    {
        const char8_t* id;
        SelectionDomain domain;
        const char8_t* icon;
    };

    /// The view's one ordered option table: the option vector, keyboard order and id lookup all derive from this.
    inline static constexpr SelectionDomainSpec kSelectionDomainSpecs[] = {
        { u8"part", SelectionDomain::Occurrence, u8":/brepstudio/icons/select_part.svg" },
        { u8"face", SelectionDomain::Face, u8":/brepstudio/icons/select_face.svg" },
        { u8"edge", SelectionDomain::Edge, u8":/brepstudio/icons/select_edge.svg" },
        { u8"body", SelectionDomain::Body, u8":/brepstudio/icons/select_body.svg" },
    };

    static std::optional<SelectionDomain> domainForOptionId(const vn::String& id)
    {
        if (id.empty()) {
            return std::nullopt;
        }
        for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
            if (id == spec.id) {
                return spec.domain;
            }
        }
        return std::nullopt;
    }

    static vn::String optionIdForDomain(const SelectionDomain domain)
    {
        for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
            if (spec.domain == domain) {
                return vn::String(spec.id);
            }
        }
        return {};
    }

    static vn::String optionLabelForDomain(const SelectionDomain domain)
    {
        switch (domain) {
        case SelectionDomain::Occurrence: return vn::appfw::translate("brepstudio", "Part");
        case SelectionDomain::Face: return vn::appfw::translate("brepstudio", "Face");
        case SelectionDomain::Edge: return vn::appfw::translate("brepstudio", "Edge");
        case SelectionDomain::Body: return vn::appfw::translate("brepstudio", "Body");
        case SelectionDomain::Vertex:
        case SelectionDomain::Shell: break;
        }
        return {};
    }

    BrepDocument*                                              document_ = nullptr;
    vn::appfw::gui::RenderControl*                             control_ = nullptr;
    std::unique_ptr<BrepPickTool>                              pick_tool_;
    vn::Connection                                             content_connection_;
    vn::sptr<vn::graphics::SceneView>                          view_;
    vn::sptr<vn::graphics::Scene>                              edge_scene_;
    BrepScene                                                  scene_;
    BrepSelection                                              selection_;
    BrepHighlight                                              highlight_;
    std::unordered_set<vn::brep::OccurrencePath, vn::brep::OccurrencePathHash> hidden_;
    std::vector<vn::appfw::gui::SelectionDomainOption>          selection_domain_options_;
    vn::String                                                 selection_summary_cache_;
    BrepDisplayMode                                            display_mode_{ kBrepDefaultDisplayMode };
    bool                                                       fitted_{ false };
    bool                                                       opening_domain_applied_{ false };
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

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QWidget>

#include <QVBoxLayout>

#include <vine/Ptr.hpp>
#include <vine/Signal.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Point3.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/Selection.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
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
#include "MeshFraming.hpp"
#include "MeshHighlight.hpp"
#include "MeshPickTool.hpp"
#include "MeshScene.hpp"
#include "MeshSelection.hpp"
#include "MeshVisibility.hpp"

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
 *   visibility, and it translates `SelectionChange` into its public signals. `gui::SelectionDomains` exposes the
 *   offered mode table and `gui::SelectionSummary` reports the active domain's localized selection summary for the
 *   status bar (empty when nothing is selected).
 * - Selection and visibility are view state addressed by model indices/addresses, never scene pointers: the scene
 *   is rebuilt on every content change and the model index survives. Commands and the structure panel read/write
 *   the same view API.
 */
class MeshRenderView final : public vn::appfw::gui::DocumentView,
                             public vn::appfw::gui::View3D,
                             public vn::appfw::gui::SelectionDomains,
                             public vn::appfw::gui::SelectionSummary {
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
        for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
            selection_domain_options_.push_back(vn::appfw::gui::SelectionDomainOption{
              vn::String(spec.id), optionLabelForDomain(spec.domain), vn::appfw::gui::Icon(vn::String(spec.icon)) });
        }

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

    /// @return Selected model node indices in ascending order.
    std::span<const std::uint32_t> selectedNodes() const noexcept
    {
        return selection_.selectedNodes();
    }

    /// @return Active typed selection domain (Node or Triangle).
    SelectionDomain activeDomain() const noexcept
    {
        return selection_.activeDomain();
    }

    /**
     * @brief Switches the active typed selection domain and applies the domain-group rules.
     *
     * @details
     * - `Node` and `Triangle` are exclusive groups, so switching to one clears the other through the shared
     *   framework rule.
     *
     * @param domain New active selection domain.
     */
    void setActiveDomain(SelectionDomain domain);

    /**
     * @brief Returns this view's ordered offered selection-domain options (borrowed for the view's lifetime).
     *
     * @return The ordered option table `node`/`triangle`.
     */
    std::span<const vn::appfw::gui::SelectionDomainOption> selectionDomains() const override
    {
        return selection_domain_options_;
    }

    /**
     * @brief Returns the offered active selection-domain id.
     *
     * @return `node` or `triangle` (both product domains are offered).
     */
    vn::String activeSelectionDomain() const override
    {
        return optionIdForDomain(selection_.activeDomain());
    }

    /**
     * @brief Switches to one offered selection domain by its stable option id.
     *
     * @param id Offered option id (`node` or `triangle`).
     * @return true when @p id is offered and active; false for an empty or unknown id.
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
     * - In `Node` mode a single selected node reads as its model-node name, several nodes read as `%1 node(s)`, and
     *   a Node-mode triangle chord (no selected node) reads as the selected triangle count. In `Triangle` mode it
     *   reads as the selected triangle count. Empty when nothing is selected.
     *
     * @return Translated display summary, or an empty string.
     */
    vn::String selectionSummary() const override
    {
        const auto* mesh_document = document_;
        const auto* model = mesh_document != nullptr ? mesh_document->model() : nullptr;
        if (model == nullptr) {
            return {};
        }
        switch (selection_.activeDomain()) {
        case SelectionDomain::Node: {
            const std::span<const std::uint32_t> nodes = selection_.selectedNodes();
            if (nodes.size() == 1u) {
                if (nodes[0] < model->nodes().size()) {
                    const vn::String& name = model->nodes()[nodes[0]].name;
                    return name.empty() ? vn::appfw::translate("meshstudio", "(unnamed node)") : name;
                }
                return {};
            }
            if (!nodes.empty()) {
                return selectionCountText(nodes.size(),
                                          vn::appfw::translate("meshstudio", "%1 node"),
                                          vn::appfw::translate("meshstudio", "%1 nodes"));
            }
            return selectionCountText(selection_.selectedTriangles().size(),
                                      vn::appfw::translate("meshstudio", "%1 triangle"),
                                      vn::appfw::translate("meshstudio", "%1 triangles"));
        }
        case SelectionDomain::Triangle:
            return selectionCountText(selection_.selectedTriangles().size(),
                                      vn::appfw::translate("meshstudio", "%1 triangle"),
                                      vn::appfw::translate("meshstudio", "%1 triangles"));
        }
        return {};
    }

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
     * @brief Applies one selection mode to one model node and highlights every leaf it draws.
     *
     * @details
     * - Selecting a node is a `Node`-domain act: `Replace`, `Add` and `Toggle` clear the triangle selection and
     *   select `Node`; `Remove` only removes the node from the set.
     * - An index with no scene node is ignored (`Remove`/`Add`/`Toggle`) or clears the node set (`Replace`); node
     *   selection survives a rebuild by model index and is dropped only when the node disappears.
     *
     * @param index Model node index.
     * @param mode  Selection mode; defaults to replacing the node set with this node.
     */
    void selectNode(std::uint32_t index, SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Applies one selection mode to a set of model nodes.
     *
     * @details
     * - Indices with no scene node are dropped before the selection state sees them. `Replace` with an empty (or
     *   entirely invalid) list clears the node set in the `Node` domain.
     *
     * @param indices Model node indices.
     * @param mode    Selection mode; defaults to replacing the node set.
     */
    void selectNodes(std::span<const std::uint32_t> indices, SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Selects every effectively visible element of the active domain.
     *
     * @details
     * - `Node` domain: every model node whose placement is effectively visible (a hidden node and its subtree are
     *   excluded). `Triangle` domain: every triangle of every mesh entry drawn by an effectively visible node. The
     *   selection replaces the active domain's set; the other domain stays cleared by the exclusive-group rule.
     * - View state only: never marks the document dirty and never adds history.
     *
     * @return true when the active domain had at least one visible element; false when nothing was visible.
     */
    bool selectAll();

    /**
     * @brief Replaces the active domain's selection with its complement among the effectively visible elements.
     *
     * @details
     * - The population is the same visible one `selectAll()` uses: visible nodes or the triangles drawn by visible
     *   nodes. Anything selected outside that population (for example a hidden node) is dropped, since the result is
     *   the visible complement.
     * - View state only: never marks the document dirty and never adds history.
     *
     * @return true when the active domain had at least one visible element; false when nothing was visible.
     */
    bool invertSelection();

    /**
     * @brief Reports whether the active domain has at least one effectively visible element.
     *
     * @details
     * - The same population `selectAll()` acts on, checked without building the full triangle list: a command item
     *   asks this before the click to grey out Select All / Invert when nothing can be selected.
     *
     * @return true when the active domain has a visible node or a visible triangle.
     */
    bool hasVisiblePopulation() const;

    /// Clears every selection fact (nodes and triangles); the active domain is kept.
    void clearSelection();

    /**
     * @brief Hides or shows one model node's subtree.
     *
     * @details
     * - Visibility is view state and never dirties the document. Hidden node indices survive scene rebuilds and are
     *   re-applied to the new scene nodes.
     * - A selection that addresses an element the new visibility hides is pruned: selected nodes that are no longer
     *   effectively visible and selected triangles whose entry no visible node draws are removed (the active domain
     *   stays unchanged). The change fires `visibilityChanged` after the state and the pruned selection are final.
     *
     * @param index   Model node index.
     * @param visible false hides the node and its subtree.
     */
    void setNodeVisible(std::uint32_t index, bool visible);

    /// @return Whether the node's own visibility flag is set (an ancestor may still hide it).
    bool isNodeVisible(std::uint32_t index) const
    {
        return visibility_.isVisible(index);
    }

    /// @return Whether at least one node is hidden (the Show All population).
    bool hasHiddenNodes() const noexcept
    {
        return visibility_.hasHidden();
    }

    /// Fires after visibility changed, including the selection pruning that hiding caused.
    vn::Signal<MeshRenderView&> visibilityChanged;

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

    /**
     * @brief Aims the camera at the current selection: the selected nodes, or the world box of the selected triangles.
     *
     * @details
     * - A node selection frames the union of the selected nodes' world boxes (the same box rule as `frameNode()`).
     *   With no node selected, a triangle selection frames the union of its triangles in world space, applying every
     *   node placement's accumulated transform so the camera fits what is on screen. Returns false when nothing is
     *   selected or the selection names no valid geometry.
     *
     * @return true when the camera was reframed; false when there is nothing to frame.
     */
    bool frameSelection();

    /**
     * @brief Shows every hidden model node in the view.
     *
     * @details
     * - Clears the view's hidden set and re-enables every scene node; view state only, never dirties the document.
     */
    void showAll();

    /**
     * @brief Hides every selected model node through the same visibility path as `setNodeVisible()`.
     *
     * @details
     * - Snapshots the selected node set before hiding prunes it, so a multi-node selection hides completely.
     * - Shares one implementation with the view's `H` chord and the `hide_selected` command.
     *
     * @return true when at least one node was selected and hidden; false when nothing was selected.
     */
    bool hideSelectedNodes();

    /**
     * @brief Returns the model node indices whose placement is effectively visible (no hidden ancestor).
     *
     * @details
     * - A hidden node hides its whole subtree (the same hard gate `setNodeVisible()` applies), so the traversal stops
     *   at a hidden node. Cyclic references are cut at the second visit.
     *
     * @return Visible node indices in traversal order (root first); empty when the document draws no visible node.
     */
    std::vector<std::uint32_t> visibleNodes() const;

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
    /// Formats a selected count through a singular/plural template carrying `%1`; empty when nothing is selected.
    static vn::String selectionCountText(std::size_t selected, const vn::String& singular_template,
                                         const vn::String& plural_template);

    /// Recomputes `selectionSummary()` and fires `selectionSummaryChanged` only when the text changed.
    void updateSelectionSummary();

    /// Builds the scene tables and installs the root, recipe and retained visibility on the render control.
    void buildScene();

    /// Aims the camera at one world-space box; false when no view or an invalid box is available.
    bool frameBox(const vn::geom::spatial::Aabbd& box);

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
     * - `Ctrl+A` selects every effectively visible element of the active domain; `Ctrl+I` inverts it.
     * - `F` frames the current selection; `H` hides the selected nodes; `Alt+H` shows every hidden node.
     * - Bare 1/2 (top row or numpad) switch Node/Triangle; modified digits stay with the host.
     * - Bare `Escape` clears a non-empty selection and keeps the active domain.
     *
     * @param event Key event.
     * @return true when consumed.
     */
    bool handleKey(const vn::windowing::KeyEvent& event);

    /// @return Effectively visible node indices that exist in the scene table, ascending.
    std::vector<std::uint32_t> visibleNodePopulation() const;

    /// @return Triangles of every entry drawn by an effectively visible scene node, ascending by `TriangleRef`.
    std::vector<kit::TriangleRef> visibleTrianglePopulation() const;

    /**
     * @brief Removes selection entries that the current visibility and scene no longer show.
     *
     * @details
     * - Selected nodes not in `visibleNodePopulation()` and selected triangles whose entry no visible node draws are
     *   removed through `SelectionMode::Remove`, so the active domain is never changed by hiding.
     *
     * @return What changed (empty when every selected element is still visible).
     */
    SelectionChange pruneHiddenSelection();

    /// Rebuilds every highlight from the current selection and scene tables.
    void refreshHighlights();

    /// Applies one selection change: refreshes visuals when needed, emits signals and optionally requests a frame.
    void applySelectionChange(const SelectionChange& change, bool render_frame = true);

    /// Emits the public signals and ability events named by @p change.
    void emitSelectionChange(const SelectionChange& change);

    /// Maps a digit key to a zero-based option index, or -1 for a non-digit.
    static int digitOptionIndex(vn::windowing::KeyCode code) noexcept;

    /// One offered selection domain: its stable option id, the product domain it activates and its picker icon.
    struct SelectionDomainSpec
    {
        const char8_t* id;
        SelectionDomain domain;
        const char8_t* icon;
    };

    /// The view's one ordered option table: the option vector, keyboard order and id lookup all derive from this.
    inline static constexpr SelectionDomainSpec kSelectionDomainSpecs[] = {
        { u8"node", SelectionDomain::Node, u8":/meshstudio/icons/select_node.svg" },
        { u8"triangle", SelectionDomain::Triangle, u8":/meshstudio/icons/select_triangle.svg" },
    };

    /// Maps an offered option id to the product domain, or nullopt for empty/unknown ids.
    static std::optional<SelectionDomain> domainForOptionId(const vn::String& id);

    /// Maps a product domain to its offered option id.
    static vn::String optionIdForDomain(SelectionDomain domain);

    /// Returns the translated label of an offered domain.
    static vn::String optionLabelForDomain(SelectionDomain domain);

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
    /// View-owned visibility state (hidden model node indices), retained across scene rebuilds.
    MeshVisibility visibility_;
    /// Camera fitted to the whole model once after first activation.
    bool fitted_ = false;
    /// The view's one ordered offered selection-domain option table.
    std::vector<vn::appfw::gui::SelectionDomainOption> selection_domain_options_;
    /// Last summary announced through `selectionSummaryChanged`.
    vn::String selection_summary_cache_;
};

inline void MeshRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // The scene is this view's, but building retries until the control is laid out: install once.
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

inline vn::String MeshRenderView::selectionCountText(std::size_t selected, const vn::String& singular_template,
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

inline void MeshRenderView::updateSelectionSummary()
{
    vn::String summary = selectionSummary();
    if (summary == selection_summary_cache_) {
        return;
    }
    selection_summary_cache_ = std::move(summary);
    vn::EventArgs args;
    selectionSummaryChanged.trigger(*this, args);
}

inline void MeshRenderView::emitSelectionChange(const SelectionChange& change)
{
    if (hasNodeSelectionChange(change)) {
        selectionChanged.trigger(*this);
    }
    if (change.activeDomainChanged()) {
        vn::EventArgs args;
        activeSelectionDomainChanged.trigger(*this, args);
    }
    if (hasTriangleSelectionChange(change)) {
        triangleSelectionChanged.trigger(*this);
    }
    updateSelectionSummary();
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

inline void MeshRenderView::setActiveDomain(SelectionDomain domain)
{
    applySelectionChange(selection_.setActiveDomain(domain));
}

inline int MeshRenderView::digitOptionIndex(const vn::windowing::KeyCode code) noexcept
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

inline std::optional<SelectionDomain> MeshRenderView::domainForOptionId(const vn::String& id)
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

inline vn::String MeshRenderView::optionIdForDomain(const SelectionDomain domain)
{
    for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
        if (spec.domain == domain) {
            return vn::String(spec.id);
        }
    }
    return {};
}

inline vn::String MeshRenderView::optionLabelForDomain(const SelectionDomain domain)
{
    switch (domain) {
    case SelectionDomain::Node: return vn::appfw::translate("meshstudio", "Node");
    case SelectionDomain::Triangle: return vn::appfw::translate("meshstudio", "Triangle");
    }
    return {};
}

inline void MeshRenderView::selectNode(const std::uint32_t index, const SelectionMode mode)
{
    const std::uint32_t single = index;
    selectNodes(std::span<const std::uint32_t>(&single, 1u), mode);
}

inline void MeshRenderView::selectNodes(const std::span<const std::uint32_t> indices, const SelectionMode mode)
{
    std::vector<std::uint32_t> accepted;
    accepted.reserve(indices.size());
    for (const std::uint32_t index : indices) {
        if (scene_.hasNode(index)) {
            accepted.push_back(index);
        }
    }
    applySelectionChange(selection_.selectNodes(accepted, mode));
}

inline void MeshRenderView::clearSelection()
{
    applySelectionChange(selection_.clearAll());
}

inline std::vector<std::uint32_t> MeshRenderView::visibleNodePopulation() const
{
    std::vector<std::uint32_t> nodes = visibleNodes();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [this](const std::uint32_t index) { return !scene_.hasNode(index); }),
                nodes.end());
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    return nodes;
}

inline std::vector<kit::TriangleRef> MeshRenderView::visibleTrianglePopulation() const
{
    std::vector<kit::TriangleRef> triangles;
    if (document_ == nullptr || document_->model() == nullptr) {
        return triangles;
    }
    const vn::models::Model& model = *document_->model();
    std::vector<bool>        visited_entry(model.meshes().size(), false);
    for (const std::uint32_t node_index : visibleNodes()) {
        if (node_index >= model.nodes().size() || !scene_.hasNode(node_index)) {
            continue;
        }
        for (const std::uint32_t entry_index : model.nodes()[node_index].meshes) {
            if (entry_index >= model.meshes().size() || visited_entry[entry_index]) {
                continue;
            }
            visited_entry[entry_index] = true;
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh == nullptr) {
                continue;
            }
            const auto triangle_count = static_cast<std::uint32_t>(entry.mesh->triangleCount());
            for (std::uint32_t triangle = 0; triangle < triangle_count; ++triangle) {
                triangles.push_back(kit::TriangleRef{ entry_index, triangle });
            }
        }
    }
    // Visible nodes arrive in traversal order, so entries can be discovered out of index order; the selection set is
    // ordered by TriangleRef and the complement below needs both lists sorted the same way.
    std::sort(triangles.begin(), triangles.end());
    return triangles;
}

inline bool MeshRenderView::selectAll()
{
    if (selection_.activeDomain() == SelectionDomain::Node) {
        const std::vector<std::uint32_t> population = visibleNodePopulation();
        if (population.empty()) {
            return false;
        }
        applySelectionChange(selection_.selectNodes(population, SelectionMode::Replace));
        return true;
    }
    const std::vector<kit::TriangleRef> population = visibleTrianglePopulation();
    if (population.empty()) {
        return false;
    }
    applySelectionChange(selection_.selectTriangles(population, SelectionMode::Replace));
    return true;
}

inline bool MeshRenderView::invertSelection()
{
    if (selection_.activeDomain() == SelectionDomain::Node) {
        const std::vector<std::uint32_t> population = visibleNodePopulation();
        if (population.empty()) {
            return false;
        }
        const std::span<const std::uint32_t> current = selection_.selectedNodes();
        std::vector<std::uint32_t>          complement;
        complement.reserve(population.size());
        std::set_difference(population.begin(), population.end(), current.begin(), current.end(),
                            std::back_inserter(complement));
        applySelectionChange(selection_.selectNodes(complement, SelectionMode::Replace));
        return true;
    }
    const std::vector<kit::TriangleRef>   population = visibleTrianglePopulation();
    if (population.empty()) {
        return false;
    }
    const std::span<const kit::TriangleRef> current = selection_.selectedTriangles();
    std::vector<kit::TriangleRef>           complement;
    complement.reserve(population.size());
    std::set_difference(population.begin(), population.end(), current.begin(), current.end(),
                        std::back_inserter(complement));
    applySelectionChange(selection_.selectTriangles(complement, SelectionMode::Replace));
    return true;
}

inline bool MeshRenderView::hasVisiblePopulation() const
{
    if (document_ == nullptr || document_->model() == nullptr) {
        return false;
    }
    const vn::models::Model& model = *document_->model();
    if (selection_.activeDomain() == SelectionDomain::Node) {
        for (const std::uint32_t node_index : visibleNodes()) {
            if (scene_.hasNode(node_index)) {
                return true;
            }
        }
        return false;
    }
    for (const std::uint32_t node_index : visibleNodes()) {
        if (node_index >= model.nodes().size() || !scene_.hasNode(node_index)) {
            continue;
        }
        for (const std::uint32_t entry_index : model.nodes()[node_index].meshes) {
            if (entry_index >= model.meshes().size()) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh != nullptr && entry.mesh->triangleCount() > 0u) {
                return true;
            }
        }
    }
    return false;
}

inline void MeshRenderView::setNodeVisible(std::uint32_t index, bool visible)
{
    if (index >= scene_.nodeCount() || !scene_.hasNode(index)) {
        return;
    }
    if (visibility_.isVisible(index) == visible) {
        scene_.setNodeVisible(index, visible); // idempotent; a rebuild has already re-applied the stored flag
        return;
    }
    visibility_.setVisible(index, visible);
    scene_.setNodeVisible(index, visible);
    const SelectionChange pruned = pruneHiddenSelection();
    if (pruned.any()) {
        applySelectionChange(pruned, false);
    }
    else {
        refreshHighlights();
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    visibilityChanged.trigger(*this);
}

inline bool MeshRenderView::frameBox(const vn::geom::spatial::Aabbd& box)
{
    if (view_ == nullptr || !box.isValid()) {
        return false;
    }
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
    if (manipulator == nullptr || !manipulator->fitToBox(box)) {
        return false;
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    return true;
}

inline bool MeshRenderView::frameNode(std::uint32_t index)
{
    const vn::sptr<vn::graphics::Node> node = scene_.nodeForFrame(index);
    if (node == nullptr) {
        return false;
    }
    return frameBox(node->boundingBox());
}

inline bool MeshRenderView::frameSelection()
{
    const vn::models::Model* model = document_ != nullptr ? document_->model() : nullptr;
    if (model == nullptr) {
        return false;
    }
    const std::optional<vn::geom::spatial::Aabbd> box = selectionFrameBox(*model, scene_, selection_);
    return box.has_value() && frameBox(*box);
}

inline std::vector<std::uint32_t> MeshRenderView::visibleNodes() const
{
    if (document_ == nullptr || document_->model() == nullptr) {
        return {};
    }
    return visibility_.visibleNodes(*document_->model());
}

inline void MeshRenderView::showAll()
{
    const bool changed = visibility_.showAll();
    for (std::uint32_t index = 0; index < scene_.nodeCount(); ++index) {
        if (scene_.hasNode(index)) {
            scene_.setNodeVisible(index, true);
        }
    }
    refreshHighlights();
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    if (changed) {
        visibilityChanged.trigger(*this);
    }
}

inline bool MeshRenderView::hideSelectedNodes()
{
    const std::vector<std::uint32_t> nodes(selectedNodes().begin(), selectedNodes().end());
    if (nodes.empty()) {
        return false;
    }
    for (const std::uint32_t index : nodes) {
        setNodeVisible(index, false);
    }
    return true;
}

inline SelectionChange MeshRenderView::pruneHiddenSelection()
{
    SelectionChange change;
    if (document_ == nullptr || document_->model() == nullptr) {
        return change;
    }
    const vn::models::Model& model = *document_->model();
    const std::vector<std::uint32_t> visible = visibleNodes();
    std::vector<std::uint32_t> hidden_nodes;
    for (const std::uint32_t index : selection_.selectedNodes()) {
        if (index >= model.nodes().size() || !scene_.hasNode(index) ||
            std::find(visible.begin(), visible.end(), index) == visible.end()) {
            hidden_nodes.push_back(index);
        }
    }
    if (!hidden_nodes.empty()) {
        change |= selection_.selectNodes(hidden_nodes, SelectionMode::Remove);
    }

    std::vector<bool> entry_visible(model.meshes().size(), false);
    for (const std::uint32_t node_index : visible) {
        if (node_index >= model.nodes().size() || !scene_.hasNode(node_index)) {
            continue;
        }
        for (const std::uint32_t entry_index : model.nodes()[node_index].meshes) {
            if (entry_index < entry_visible.size()) {
                const vn::models::Model::Entry& entry = model.meshes()[entry_index];
                if (entry.mesh != nullptr && entry.mesh->triangleCount() > 0u) {
                    entry_visible[entry_index] = true;
                }
            }
        }
    }
    std::vector<kit::TriangleRef> hidden_triangles;
    for (const kit::TriangleRef& ref : selection_.selectedTriangles()) {
        if (ref.entry >= entry_visible.size() || !entry_visible[ref.entry]) {
            hidden_triangles.push_back(ref);
        }
    }
    if (!hidden_triangles.empty()) {
        change |= selection_.selectTriangles(hidden_triangles, SelectionMode::Remove);
    }
    return change;
}

inline bool MeshRenderView::handleKey(const vn::windowing::KeyEvent& event)
{
    if (!event.pressed || event.repeat) {
        return false;
    }
    if (event.code == vn::windowing::KeyCode::A &&
        vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control)) {
        selectAll();
        return true;
    }
    if (event.code == vn::windowing::KeyCode::I &&
        vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Control)) {
        invertSelection();
        return true;
    }
    if (event.code == vn::windowing::KeyCode::H && event.modifiers == vn::windowing::ModifierKey::Alt) {
        if (!hasHiddenNodes()) {
            return false;
        }
        showAll();
        return true;
    }
    if (event.modifiers != vn::windowing::ModifierKey::None) {
        return false;
    }
    switch (event.code) {
        case vn::windowing::KeyCode::Escape:
            if (selection_.selectedNodes().empty() && selection_.selectedTriangles().empty()) {
                return false;
            }
            clearSelection();
            return true;
        case vn::windowing::KeyCode::F:
            if (selection_.selectedNodes().empty() && selection_.selectedTriangles().empty()) {
                return false;
            }
            return frameSelection();
        case vn::windowing::KeyCode::H:
            return hideSelectedNodes();
        default:
            break;
    }
    const int option_index = digitOptionIndex(event.code);
    if (option_index < 0 || static_cast<std::size_t>(option_index) >= selection_domain_options_.size()) {
        return false;
    }
    return setActiveSelectionDomain(selection_domain_options_[static_cast<std::size_t>(option_index)].id);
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
    for (const std::uint32_t index : visibility_.hiddenNodes()) {
        if (scene_.hasNode(index)) {
            scene_.setNodeVisible(index, false);
        }
    }
    std::vector<std::uint32_t> stale_selection;
    for (const std::uint32_t index : selection_.selectedNodes()) {
        if (!scene_.hasNode(index)) {
            stale_selection.push_back(index);
        }
    }
    if (!stale_selection.empty()) {
        pending |= selection_.selectNodes(stale_selection, SelectionMode::Remove);
    }

    // Frame-rate readout, axis gizmo and the interactive ViewCube stay recipe fields.
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.gizmo_overlay                  = true;
    recipe.stats_overlay                  = true;
    recipe.view_cube_overlay              = true;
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
        updateSelectionSummary();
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

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QWidget>

#include <QVBoxLayout>

#include <vine/Colorf.hpp>
#include <vine/Signal.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/raw_ptr.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/View3D.hpp>

#include <vine/graphics/AxesMarker.hpp>
#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/OrbitCameraManipulator.hpp>
#include <vine/graphics/RayIntersection.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "RoboticsDocument.hpp"
#include "SceneBuild.hpp"

namespace robotstudio
{

/**
 * @brief The view's click tool: it hands the geometry under the cursor back to the view.
 *
 * @details
 * - A CLICK IS `Claim::OnRelease`: the press only arms the gesture, and it counts as a click when the release is still
 *   inside the router's slop. A drag past the slop goes to navigation (the camera turns as before), so "turn the
 *   camera" and "select something" are two routing rules rather than two distance tests in this class.
 * - PICKING HAS ONE SPELLING: `ToolContext::picker()` - viewport, camera, scene and "the frame the user saw" all come
 *   from the view, and this class keeps no copy of any of them (`graphics-interaction.md` `N4`). The hit travels back
 *   unchanged; the view turns it into "which object" through the build's leaf table.
 * - Only the left button is claimed; every other button answers `Claim::None` and stays with the window and navigation.
 * - A press changes nothing: it may become a navigation drag, and then it was never this tool's gesture.
 */
class RobotPickTool final : public vn::graphics::Tool {
  public:
    /// One click's callback: the scene hit at the cursor.
    using Click = std::function<void(const vn::graphics::RayIntersectionResult& hit)>;

    /**
     * @brief Builds a click tool.
     *
     * @param on_click What the view does with a hit.
     */
    explicit RobotPickTool(Click on_click)
      : on_click_(std::move(on_click))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context; // valid for the whole activation; this class borrows it and keeps nothing from it
    }

    void onDeactivate() override
    {
        context_ = nullptr;
    }

    Claim onPress(const vn::windowing::MouseEvent& event) override
    {
        // The left button arms one click; every other button belongs to navigation or the window.
        return event.button == vn::windowing::MouseButton::Left ? Claim::OnRelease : Claim::None;
    }

    void onMove(const vn::windowing::MouseEvent& event) override
    {
        (void)event; // no hover feedback; while a press is armed the move belongs to navigation
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        if (context_ == nullptr || !on_click_) {
            return;
        }
        // Every visible layer is pickable: this view draws no overlay geometry, so there is nothing to exclude.
        on_click_(context_->picker().pick(event.x, event.y));
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason; // a press changes nothing, so a cancelled gesture has nothing to undo
    }

  private:
    Click                     on_click_;
    /// The view's live answers; valid only while the tool is active.
    vn::graphics::ToolContext* context_{ nullptr };
};

/**
 * @brief The one 3D view of both robot documents: it draws the posed scene the document answers.
 *
 * @details
 * - ONE VIEW FOR TWO DOCUMENT TYPES (2.4): the pose walk, the geometry, the picking, the highlight and the framing are
 *   identical for a device and a workcell, so the two documents answer the same `SceneSource` and this class is
 *   registered for both type ids. A second view class would be a copy that drifts the first time one gains a feature.
 * - ONE DOCUMENT, ONE VIEW, ITS OWN RESOURCES: the view owns its `RenderControl` (its own surface, session, device and
 *   pipelines), so two open documents keep two cameras and two scenes, and switching tabs is a page change rather than
 *   a hand-over. The scene and the controls come up lazily, the first time the document is really shown.
 * - THE CONVERSION IS NOT HERE: `sceneFromSource` walks the document and this class only consumes its result. The
 *   robotics-to-graphics walk therefore has exactly one home (`C7`), and this class holds no workcell logic at all.
 * - SELECTION IS VIEW STATE ADDRESSED BY OBJECT IDENTITY (2.9): the selected `SceneObject` is a borrowed pointer into
 *   the document, plus - when a leaf was picked - the link and visual inside it. Nothing is written to the document,
 *   nothing is saved, nothing dirties. A rebuild re-finds the object in the new build; an object that disappeared
 *   clears the selection and says so.
 * - THE HIGHLIGHT IS A MATERIAL SWAP: every leaf of the selected object draws with the view's highlight material and
 *   gets its own material back on deselect, exactly as MeshStudio highlights a part. No overlay geometry is added, so
 *   a click can never hit the highlight instead of the object.
 * - A POSE CHANGE RE-POSES, IT DOES NOT REBUILD (2.11): `RoboticsDocument::poseChanged` means "the same objects are in
 *   another place", so the view rewrites the transforms its build recorded (`reposeScene`) and draws one frame;
 *   the geometry, the leaf table, the selection and the camera all stay. A content change is still a rebuild, because
 *   then the objects themselves may differ.
 * - VISIBILITY IS VIEW STATE TOO: hiding an object hides its subtree in the picture and leaves the document clean
 *   (`G13` - that is "how it is looked at", not "what the model is").
 * - AN EMPTY PICTURE STILL HAS A ROOT FRAME: a document that draws no geometry yet (a new device is one base link
 *   with no visuals; a new scene has no object) shows the root frame of its scene as a coordinate-frame marker.
 *   The marker is view-owned decoration - it is not in the leaf table, so a click cannot select it, and it never
 *   dirties the document. Without it an empty document is a blank area that reads as a failed render.
 * - THE CORNER GIZMO IS PART OF THE PICTURE: the view declares the recipe's axis-gizmo overlay, so every document's
 *   picture carries the bottom-left world-orientation gizmo; it mirrors this view's camera, so two open documents
 *   each turn their own.
 * - It answers `gui::View3D`, so a command reaches the picture through the view's `viewer()` and asks for a frame
 *   without knowing a control type.
 *
 * Like the other plugin-private classes, it is header-only: a case can include it and drive the same code the plugin
 * registers, without loading the plugin's shared module.
 */
class SceneRenderView final : public vn::appfw::gui::DocumentView, public vn::appfw::gui::View3D {
  public:
    /// `selectedLink()` / `indexOf()`: "this is not inside any link".
    static constexpr std::uint32_t kNoLink = robotstudio::kNoLink;

    /// The name of the view-owned root-frame marker a geometry-less picture shows.
    static constexpr const char8_t* kRootFrameMarkerName = u8"root frame";

    /**
     * @brief Builds one document's view, with its own render control.
     *
     * @param document The document to present; outlives the view (the host destroys the view when the document
     *                 closes).
     */
    explicit SceneRenderView(RoboticsDocument& document)
      : DocumentView(document, new QWidget())
      , document_(&document)
      , pick_tool_(std::make_unique<RobotPickTool>(
          [this](const vn::graphics::RayIntersectionResult& hit) { selectAt(hit); }))
    {
        // The view's own render control fills the view's widget and lives exactly as long as the view.
        control_     = new vn::appfw::gui::RenderControl();
        auto* layout = new QVBoxLayout(impl<QWidget>());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(control_->impl<QWidget>());

        // THE PICTURE HAS THE CORNER ORIENTATION GIZMO: the HUD pass is a RECIPE fact (`gizmo_overlay`), and the
        // style's default `show_gizmo` is what shows it. Stated here - construction gives a host the window before
        // the first attach (see RenderControl) - so the first frame is already drawn with it.
        vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
        recipe.gizmo_overlay                  = true;
        (void)control_->setRecipe(recipe);

        // A content change invalidates the whole build: the subtree, the address tables and every pointer in them.
        content_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onContentChanged(); });
        // A pose change does not: the same nodes move, and re-writing their transforms is the whole refresh.
        pose_connection_ = document_->poseChanged.connect([this](RoboticsDocument&) { onPoseChanged(); });
    }

    ~SceneRenderView() override
    {
        // The tool is only LOANED to the input router: take it back before the view goes, while the tool, the callback
        // and the view are all still whole (a destructor never runs client code).
        if (view_ != nullptr) {
            view_->deactivateTool();
        }
    }

  public:
    /**
     * @brief What goes into the central area: this view, with its own render control.
     *
     * @return This view.
     */
    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    /**
     * @brief The document is on screen: build the scene the first time, then just draw.
     *
     * @details
     * - The camera is aimed at the content once; a later switch back keeps the angle the user chose, which is exactly
     *   what "one view per document instance" is for.
     */
    void activate() override;

    /**
     * @brief The document left the screen: the scene and the control stay, the running gesture does not.
     *
     * @details
     * - A switch is a focus loss for this picture: the gesture is cancelled as `FocusLost` and commits nothing.
     *   Otherwise the release could land on another page and this view's gesture would stay armed forever.
     * - The camera, the selection and the visibility survive: they are "how it is looked at", not the gesture.
     */
    void deactivate() override;

    /**
     * @brief This view's picture request.
     *
     * @return The control's viewer; its lifetime is this view's.
     */
    vn::appfw::gui::Viewer* viewer() const override
    {
        return control_->viewer();
    }

    /**
     * @brief Asks this view's control for one frame (merged into its next drawing; a no-op while off screen).
     */
    void requestFrame() override
    {
        control_->requestFrame();
    }

    /**
     * @brief This view's render control.
     *
     * @note A concrete accessor for this product and its cases, not a `gui::View3D` ability: commands go through
     *       `viewer()`.
     *
     * @return The control; its lifetime is this view's.
     */
    vn::appfw::gui::RenderControl* renderControl() const
    {
        return control_;
    }

  public:
    /**
     * @brief The selected object, or null.
     *
     * @return The object this view highlights; borrowed from the document, null when nothing is selected.
     */
    [[nodiscard]] vn::raw_ptr<const vn::robotics::workcell::SceneObject> selectedObject() const
    {
        return selected_;
    }

    /**
     * @brief The link inside the selected object, when a leaf was picked.
     *
     * @return The index into `Device::links()`, or `kNoLink` when the whole object is selected.
     */
    [[nodiscard]] std::uint32_t selectedLink() const
    {
        return selected_link_;
    }

    /**
     * @brief The visual inside the selected link (or object), when a leaf was picked.
     *
     * @return The index into the body's visuals; 0 when the whole object is selected.
     */
    [[nodiscard]] std::uint32_t selectedVisual() const
    {
        return selected_visual_;
    }

    /**
     * @brief Selects a whole object (a panel row, a command, a test).
     *
     * @details
     * - An object that is not part of the current build cannot be selected: the selection only names what is drawn.
     *
     * @param object The object to select, or null to clear the selection.
     */
    void selectObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object);

    /**
     * @brief Selects one link of a device, without a picked leaf (a link-list row, a builder).
     *
     * @details
     * - The selection is still the OBJECT plus the link index inside it (`2.9`): the highlight belongs to the object,
     *   and a surface that wants a link asks `selectedLink()`. A link out of range clears the selection instead of
     *   naming something the build does not draw.
     *
     * @param object The device the link belongs to; must be part of the current build.
     * @param link   The index into `Device::links()`.
     */
    void selectLink(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link);

    /**
     * @brief Clears the selection and returns every highlighted leaf's own material.
     */
    void clearSelection();

    /// Fired when the selection really changed (picked, cleared, or dropped because the object disappeared).
    vn::Signal<SceneRenderView&> selectionChanged;

    /**
     * @brief Shows or hides one object and its subtree.
     *
     * @details
     * - Visibility is view state: it never dirties the document and survives a rebuild for an object that still exists.
     *
     * @param object  The object to show or hide.
     * @param visible false hides the object and everything mounted on it.
     */
    void setObjectVisible(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, bool visible);

    /**
     * @brief Whether this object is drawn (an ancestor's flag is not folded in; the picture applies the gate).
     *
     * @param object The object to ask about.
     * @return true when the object is not hidden by this view.
     */
    [[nodiscard]] bool isObjectVisible(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object) const
    {
        return !hidden_.contains(object);
    }

    /**
     * @brief Aims the camera at one object's box.
     *
     * @param object The object to frame.
     * @return true when the object is drawn and the camera was re-aimed.
     */
    bool frameObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object);

    /**
     * @brief Aims the camera at the selected object.
     *
     * @return true when something is selected and the camera was re-aimed.
     */
    bool frameSelection();

    /**
     * @brief How many objects this build draws.
     *
     * @return Objects with a scene node; an object without drawable geometry is not counted.
     */
    [[nodiscard]] std::size_t objectCount() const;

    /**
     * @brief How many geometry leaves this build holds.
     *
     * @return The leaf count (one per converted visual).
     */
    [[nodiscard]] std::size_t geometryCount() const
    {
        return build_.leaves.size();
    }

    /**
     * @brief The drawn box of one object, in the scene's root frame.
     *
     * @details
     * - This is the box the view itself would frame, so a readout and `frameObject()` cannot disagree about "how big
     *   the object is" (`G1`).
     *
     * @param object The object to measure; borrowed from the document.
     * @param box    Receives the box when the object is drawn.
     * @return true when the object has a drawn node and its box is valid.
     */
    [[nodiscard]] bool objectBounds(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, vn::geom::spatial::Aabbd& box) const;

  private:
    /**
     * @brief Builds the scene and the address tables from the document's current source.
     *
     * @details
     * - An empty document builds nothing: the scene keeps no root and `activate()` shows the control's blank.
     */
    void buildScene();

    /**
     * @brief The content changed: drop the whole build and rebuild from the document.
     *
     * @details
     * - A running gesture is cancelled as `ContentChanged` first: the geometry it aimed at is about to be released.
     * - The selection and the hidden set survive by object identity; `buildScene()` re-applies both and clears a
     *   selection whose object is gone.
     * - Before the first `activate()` there is no scene to rebuild: the next `activate()` reads the new content.
     */
    void onContentChanged();

    /**
     * @brief The pose changed and the content did not: re-pose the nodes this view already built.
     *
     * @details
     * - Nothing is rebuilt, cancelled or re-selected: a joint moved, so only the transforms the document answers are
     *   written and one frame is drawn (2.11).
     */
    void onPoseChanged();

    /**
     * @brief Turns one hit into "which leaf" and selects it.
     *
     * @param hit The scene hit at the cursor; `hit.geometry == nullptr` means the click landed on nothing.
     */
    void selectAt(const vn::graphics::RayIntersectionResult& hit);

    /**
     * @brief Selects one leaf (an object, plus the link and visual inside it).
     *
     * @param entry The leaf's address in the document.
     */
    void selectLeaf(const SceneBuild::LeafEntry& entry);

    /**
     * @brief Swaps every leaf of one object to the highlight material.
     *
     * @param index Index into the current `SceneSource::objects`.
     */
    void applyHighlight(std::size_t index);

    /**
     * @brief Returns every highlighted leaf's own material and forgets the highlight.
     */
    void removeHighlight();

    /**
     * @brief Answers the highlight material, creating it once.
     *
     * @return The shared highlight material; never null.
     */
    vn::intrusive_ptr<vn::graphics::Material> ensureHighlightMaterial();

    /**
     * @brief Collects the geometry leaves of one object's node, stopping at another object's node.
     *
     * @param node The object's scene node.
     * @param out  The leaves found (appended).
     */
    void collectOwnLeaves(const vn::graphics::Node& node, std::vector<vn::graphics::Geometry*>& out) const;

    /**
     * @brief Whether a child node is another object's node (the highlight walk stops there).
     *
     * @param node The child to test.
     * @return true when the node is one of `build_.object_nodes`.
     */
    [[nodiscard]] bool isObjectNode(const vn::graphics::Node& node) const;

    /**
     * @brief Index of an object in the current source.
     *
     * @param object The object to find.
     * @return Its index, or `kNoObject`.
     */
    [[nodiscard]] std::size_t indexOf(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object) const;

    /**
     * @brief Gives the view's scene its own lights.
     *
     * @details
     * - Lights belong to the SCENE, and every view has its own scene, so every view must bring its own; without them a
     *   document falls into the backend's "no light" fallback and the geometry is drawn as flat colour.
     * - The rig's directions are world-fixed, so shading depends on the geometry alone and the same scene always
     *   presents the same contrast.
     *
     * @param scene This view's scene.
     */
    static void addLighting(vn::graphics::Scene& scene);

    /**
     * @brief Gives a material-less geometry the view's fallback material (a display policy, not a model fact).
     *
     * @param node   Subtree root.
     * @param shared The one fallback material the whole subtree shares, so the backend can batch it.
     */
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::intrusive_ptr<vn::graphics::Material>& shared);

    /**
     * @brief Adds the document's root frame as a coordinate-frame marker.
     *
     * @details
     * - It is the whole picture of a document with no geometry yet (see the class note): three arrows at the source's
     *   root frame, so an empty document reads as an empty scene and the camera has something to frame.
     * - The marker is decoration, not content: it is not added to the leaf table, so a hit on it selects nothing.
     *
     * @param root The built tree's root, which stands at the document's root frame.
     */
    static void addRootFrame(vn::graphics::Group& root);

  private:
    /// `indexOf()`'s "not part of the current build".
    static constexpr std::size_t kNoObject = static_cast<std::size_t>(-1);
    /// Arrow length of the empty picture's root-frame marker, in millimetres (the in-memory length unit).
    static constexpr double kRootFrameLength = 100.0;

    RoboticsDocument*                 document_{ nullptr };
    vn::appfw::gui::RenderControl* control_{ nullptr };
    /// The click tool: owned here, loaned to the router while the document is on screen.
    std::unique_ptr<RobotPickTool> pick_tool_;
    /// Content-change subscription; the document outlives the view, and the connection dies with the view.
    vn::Connection content_connection_;
    /// Pose-change subscription: the same objects in another place (2.11).
    vn::Connection pose_connection_;
    /// The control's view (borrowed from the control): the scene and the camera live there.
    vn::intrusive_ptr<vn::graphics::SceneView> view_;
    /// Whether the camera has been aimed at the content once.
    bool fitted_{ false };
    /// The source the current build was made from; the build's address tables are indices into its object list.
    SceneSource source_;
    /// What the source became: the node tree, the pick table and the nodes a pose writes.
    SceneBuild build_;
    /// Objects this view hides: view state, kept by identity across a rebuild.
    std::unordered_set<const vn::robotics::workcell::SceneObject*> hidden_;
    /// The selected object, its link and its visual: view state, cleared when the object disappears.
    vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected_{ nullptr };
    std::uint32_t                                          selected_link_{ kNoLink };
    std::uint32_t                                          selected_visual_{ 0 };
    /// The leaves currently showing the highlight material, with the material each one had.
    std::vector<std::pair<vn::intrusive_ptr<vn::graphics::Geometry>, vn::intrusive_ptr<vn::graphics::MaterialValues>>> highlighted_;
    /// The highlight material, created on the first selection.
    vn::intrusive_ptr<vn::graphics::Material> highlight_;
};

inline void SceneRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // the scene is this view's own, but building is retried until the control is laid out: light once
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

inline void SceneRenderView::applyDefaultMaterials(vn::graphics::Node& node,
                                                   const vn::intrusive_ptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material() == nullptr) {
            geometry->setMaterial(shared);
        }
        return;
    }
    if (auto* group = dynamic_cast<vn::graphics::Group*>(&node)) {
        for (const auto& child : group->children()) {
            if (child != nullptr) {
                applyDefaultMaterials(*child, shared);
            }
        }
    }
}

inline void SceneRenderView::addRootFrame(vn::graphics::Group& root)
{
    vn::graphics::AxesStyle style;
    style.length = kRootFrameLength;
    vn::intrusive_ptr<vn::graphics::Geometry> marker = vn::graphics::makeAxesMarker(style);
    marker->setName(vn::String(kRootFrameMarkerName));
    root.addChild(std::move(marker));
}

inline std::size_t SceneRenderView::indexOf(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object) const
{
    if (object == nullptr) {
        return kNoObject;
    }
    for (std::size_t index = 0; index < source_.objects.size(); ++index) {
        if (source_.objects[index] == object) {
            return index;
        }
    }
    return kNoObject;
}

inline std::size_t SceneRenderView::objectCount() const
{
    std::size_t count = 0;
    for (const auto& node : build_.object_nodes) {
        if (node != nullptr) {
            ++count;
        }
    }
    return count;
}

inline bool SceneRenderView::objectBounds(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                                          vn::geom::spatial::Aabbd& box) const
{
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return false;
    }
    box = build_.object_nodes[index]->boundingBox();
    return box.isValid();
}

inline vn::intrusive_ptr<vn::graphics::Material> SceneRenderView::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_intrusive<vn::graphics::Material>();
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

inline void SceneRenderView::collectOwnLeaves(const vn::graphics::Node& node, std::vector<vn::graphics::Geometry*>& out) const
{
    const auto* group = dynamic_cast<const vn::graphics::Group*>(&node);
    if (group == nullptr) {
        return;
    }
    for (const auto& child : group->children()) {
        if (child == nullptr) {
            continue;
        }
        if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(child.get())) {
            out.push_back(geometry);
        }
        else if (!isObjectNode(*child)) {
            // A transform node belongs to THIS object; another object's node stops the walk - that one is a different
            // thing to select.
            collectOwnLeaves(*child, out);
        }
    }
}

inline bool SceneRenderView::isObjectNode(const vn::graphics::Node& node) const
{
    for (const auto& object_node : build_.object_nodes) {
        if (object_node.get() == &node) {
            return true;
        }
    }
    return false;
}

inline void SceneRenderView::removeHighlight()
{
    // Each leaf gets its OWN material back (not an equal copy): the material is the content's fact, the view only
    // borrowed it for the highlight.
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
}

inline void SceneRenderView::applyHighlight(std::size_t index)
{
    if (index >= build_.object_nodes.size() || build_.object_nodes[index] == nullptr) {
        return;
    }
    highlight_ = ensureHighlightMaterial();

    std::vector<vn::graphics::Geometry*> leaves;
    collectOwnLeaves(*build_.object_nodes[index], leaves);
    highlighted_.reserve(leaves.size());
    for (vn::graphics::Geometry* leaf : leaves) {
        highlighted_.emplace_back(vn::intrusive_ptr<vn::graphics::Geometry>(leaf),
                                  vn::intrusive_ptr<vn::graphics::MaterialValues>(leaf->material()));
        leaf->setMaterial(highlight_);
    }
}

inline void SceneRenderView::selectObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object)
{
    if (object == nullptr) {
        clearSelection();
        return;
    }
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == kNoLink && selected_visual_ == 0) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = kNoLink;
    selected_visual_ = 0;
    applyHighlight(index);
    selectionChanged.trigger(*this);
}

inline void SceneRenderView::selectLink(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link)
{
    const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object);
    const std::size_t index = object != nullptr ? indexOf(object) : kNoObject;
    if (device == nullptr || index == kNoObject || build_.object_nodes[index] == nullptr
        || link >= device->links().size()) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == link && selected_visual_ == 0) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = link;
    selected_visual_ = 0;
    applyHighlight(index);
    selectionChanged.trigger(*this);
}

inline void SceneRenderView::selectLeaf(const SceneBuild::LeafEntry& entry)
{
    if (entry.object >= source_.objects.size()) {
        clearSelection();
        return;
    }
    const vn::robotics::workcell::SceneObject* object = source_.objects[entry.object];
    if (object == nullptr || build_.object_nodes[entry.object] == nullptr) {
        clearSelection();
        return;
    }
    if (selected_ == object && selected_link_ == entry.link && selected_visual_ == entry.visual) {
        return;
    }
    removeHighlight();
    selected_        = object;
    selected_link_   = entry.link;
    selected_visual_ = entry.visual;
    applyHighlight(entry.object);
    selectionChanged.trigger(*this);
}

inline void SceneRenderView::clearSelection()
{
    if (selected_ == nullptr) {
        return;
    }
    removeHighlight();
    selected_        = nullptr;
    selected_link_   = kNoLink;
    selected_visual_ = 0;
    selectionChanged.trigger(*this);
}

inline void SceneRenderView::setObjectVisible(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, bool visible)
{
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return;
    }
    if (visible) {
        hidden_.erase(object);
    }
    else {
        hidden_.insert(object);
    }
    build_.object_nodes[index]->setVisible(visible);
    if (control_ != nullptr) {
        control_->renderFrame();
    }
}

inline bool SceneRenderView::frameObject(vn::raw_ptr<const vn::robotics::workcell::SceneObject> object)
{
    const std::size_t index = indexOf(object);
    if (view_ == nullptr || index == kNoObject || build_.object_nodes[index] == nullptr) {
        return false;
    }
    auto* manipulator = dynamic_cast<vn::graphics::OrbitCameraManipulator*>(view_->manipulator());
    if (manipulator == nullptr || !manipulator->fitToBox(build_.object_nodes[index]->boundingBox())) {
        return false;
    }
    if (control_ != nullptr) {
        control_->renderFrame();
    }
    return true;
}

inline bool SceneRenderView::frameSelection()
{
    return selected_ != nullptr && frameObject(selected_);
}

inline void SceneRenderView::selectAt(const vn::graphics::RayIntersectionResult& hit)
{
    if (view_ == nullptr) {
        return;
    }
    if (!hit.hit || hit.geometry == nullptr) {
        clearSelection();
        control_->renderFrame();
        return;
    }
    const auto found = build_.leaves.find(hit.geometry.get());
    if (found == build_.leaves.end()) {
        clearSelection();
    }
    else {
        selectLeaf(found->second);
    }
    // A control that draws on demand still has to draw this change; the backend re-reads each draw's material every
    // frame (Material counts its own revisions), so swapping the material needs no other notification.
    control_->renderFrame();
}

inline void SceneRenderView::buildScene()
{
    source_ = document_->sceneSource();

    // The scene must be the one the control's view owns: the surface created its single SceneView up front, and a tree
    // attached to a different one would never reach the screen.
    auto* control_view = control_ != nullptr ? control_->view() : nullptr;
    if (control_view == nullptr) {
        return;
    }
    view_ = vn::intrusive_ptr<vn::graphics::SceneView>(control_view);

    // Clicks come back to this view; navigation is untouched (an unclaimed press still reaches the orbit manipulator).
    view_->activateTool(pick_tool_.get());

    build_ = sceneFromSource(source_);

    // A visual that states no material gets the view's fallback (one object, shared), so a file without materials does
    // not draw as the engine's default white.
    if (build_.root != nullptr) {
        auto fallback = vn::make_intrusive<vn::graphics::Material>();
        fallback->setBaseColor(vn::Colorf(0.72f, 0.74f, 0.78f, 1.0f));
        fallback->setRoughness(0.2f);
        applyDefaultMaterials(*build_.root, fallback);
    }

    // AN EMPTY PICTURE STILL SHOWS WHERE THE DOCUMENT IS (see the class note): a new device is one base link with no
    // visuals and a new scene has no object, so there would be nothing at all to draw - and a blank area reads as a
    // failed render. The marker is decoration, not content: it is not in the leaf table, so it cannot be picked into a
    // document address, and no document is marked dirty by a frame.
    if (build_.root != nullptr && build_.leaves.empty()) {
        addRootFrame(*build_.root);
    }

    auto scene = view_->scene();
    scene->setName(document_->title());
    scene->setRoot(build_.root);
    addLighting(*scene);

    // View state is addressed by object identity, so a rebuild re-applies it to the new nodes and forgets the entries
    // whose objects are gone (an address reused by a new object must not inherit an old decision).
    for (auto it = hidden_.begin(); it != hidden_.end();) {
        const std::size_t index = indexOf(*it);
        if (index == kNoObject) {
            it = hidden_.erase(it);
            continue;
        }
        if (build_.object_nodes[index] != nullptr) {
            build_.object_nodes[index]->setVisible(false);
        }
        ++it;
    }

    if (selected_ != nullptr) {
        const std::size_t index = indexOf(selected_);
        if (index == kNoObject || build_.object_nodes[index] == nullptr) {
            selected_        = nullptr;
            selected_link_   = kNoLink;
            selected_visual_ = 0;
            selectionChanged.trigger(*this);
        }
        else {
            applyHighlight(index);
        }
    }
}

inline void SceneRenderView::onContentChanged()
{
    if (view_ != nullptr) {
        // The geometry the running gesture aimed at is about to be released: end the gesture, commit nothing.
        view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
        if (auto scene = view_->scene()) {
            scene->setRoot(vn::intrusive_ptr<vn::graphics::Node>{});
        }
    }
    // The old nodes die with the old tree; drop what names them (highlight records and the raw posable pointers) before
    // the new build replaces both.
    removeHighlight();
    build_ = {};

    if (view_ == nullptr) {
        return; // never shown: the next activate() reads the new content
    }
    buildScene();
    control_->renderFrame();
}

inline void SceneRenderView::onPoseChanged()
{
    if (view_ == nullptr || source_.state == nullptr) {
        return; // never shown: the next activate() builds from the state as it is
    }
    reposeScene(build_, *source_.state);
    control_->renderFrame();
}

inline void SceneRenderView::activate()
{
    if (view_ == nullptr) {
        buildScene();
    }
    if (view_ == nullptr || view_->scene() == nullptr || view_->scene()->root() == nullptr) {
        return; // an empty document: the control keeps its own blank
    }

    // The host picks the moment, the control maintains the session: it is created the first time the document is
    // really laid out, and a failed attempt is retried on the next activation rather than papered over with a delay.
    control_->init();
    if (!fitted_) {
        control_->fitToScreen();
        fitted_ = true;
    }
    control_->renderFrame();
}

inline void SceneRenderView::deactivate()
{
    // A switch is a focus loss for this picture; the scene, the camera, the selection and the visibility stay.
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
}

/**
 * @brief The view factory, registered for both robot document type ids.
 *
 * - The host looks a view up by the document's type id, so the document it hands over SHOULD be a `RoboticsDocument`;
 *   a document that is not one yields null, and the host reports that the factory refused the document.
 * - Every call builds a NEW view with its own render control: one document, one view, its own resources.
 *
 * @param document The document to present.
 * @return The new view (owned by the host), or null.
 */
inline vn::appfw::gui::DocumentView* createSceneRenderView(vn::appfw::Document& document)
{
    auto* robot_document = dynamic_cast<RoboticsDocument*>(&document);
    if (robot_document == nullptr) {
        return nullptr;
    }
    return new SceneRenderView(*robot_document);
}

} // namespace robotstudio

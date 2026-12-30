#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <QWidget>

#include <QVBoxLayout>

#include <vine/Colorf.hpp>
#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/Ptr.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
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
#include "SceneSelection.hpp"

namespace robotstudio
{

/**
 * @brief The view's click/key tool: it hands a completed click or product key back to the view.
 *
 * @details
 * - A CLICK IS `Claim::OnRelease`: the press only arms the gesture, and it counts as a click when the release is still
 *   inside the router's slop. A drag past the slop goes to navigation (the camera turns as before), so "turn the
 *   camera" and "select something" are two routing rules rather than two distance tests in this class.
 * - PICKING HAS ONE SPELLING: `ToolContext::picker()` - viewport, camera, scene and "the frame the user saw" all come
 *   from the view, and this class keeps no copy of any of them (`graphics-interaction.md` `N4`). The hit travels back
 *   unchanged; the view turns it into "which object" through the build's leaf table.
 * - A KEY goes to the view's product chord callback; the view owns which keys it consumes.
 * - Only the left button is claimed; every other button answers `Claim::None` and stays with the window and navigation.
 * - A press changes nothing: it may become a navigation drag, and then it was never this tool's gesture.
 */
class RobotPickTool final : public vn::graphics::Tool {
  public:
    /// One click's callback: the scene hit at the cursor.
    using Click = std::function<void(const vn::graphics::RayIntersectionResult& hit)>;

    /// A key callback receiving a key event while this view is active; returns whether it consumed the key.
    using Key = std::function<bool(const vn::windowing::KeyEvent& event)>;

    /**
     * @brief Builds a click/key tool.
     *
     * @param on_click What the view does with a hit.
     * @param on_key   Key callback; the view owns its product chords (selection-domain digits). May be empty.
     */
    explicit RobotPickTool(Click on_click, Key on_key = {})
      : on_click_(std::move(on_click))
      , on_key_(std::move(on_key))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override;

    void onDeactivate() override;

    Claim onPress(const vn::windowing::MouseEvent& event) override;

    void onMove(const vn::windowing::MouseEvent& event) override;

    void onRelease(const vn::windowing::MouseEvent& event) override;

    bool onKey(const vn::windowing::KeyEvent& event) override;

    void onCancel(CancelReason reason) override;

  private:
    Click                     on_click_;
    Key                       on_key_;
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
 * - SELECTION IS VIEW STATE WITH TWO DOMAINS (2.9): `SceneSelection` owns the active domain and the typed object and
 *   link sets. A whole object (`Object`) and one link inside a device (`Link`) are exclusive domains; a link highlights
 *   only that link's leaves, while panels read the owning device through `selectedObject()`. Nothing is written to the
 *   document, nothing is saved, nothing dirties; a rebuild prunes keys the new build no longer holds.
 * - THE ABILITIES ARE THE FRAMEWORK'S: `gui::SelectionDomains` offers `object` / `link` from one ordered table (keys
 *   1/2 read the same table), and `gui::SelectionSummary` reports the active selection's translated name or count for
 *   the shared status presenter. Selection state stays in this view; only the offered ids/labels/icons and the
 *   summary text cross the seam.
 * - THE HIGHLIGHT IS A MATERIAL SWAP: every leaf of a selected object (or of a selected link) draws with the view's
 *   highlight material and gets its own material back on deselect, exactly as MeshStudio highlights a part. No overlay
 *   geometry is added, so a click can never hit the highlight instead of the object.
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
 * - THE HUD READOUTS ARE PART OF THE PICTURE: the view declares the recipe's axis-gizmo overlay and its frame-rate
 *   readout, so every document's picture carries the bottom-left world-orientation gizmo and the frame rate. The gizmo
 *   mirrors this view's camera, so two open documents each turn their own; the rate is measured per area, so two open
 *   documents each report their own. Whether either is SHOWN is the style's `show_gizmo` / `show_stats`, which a host
 *   may switch without rebuilding the chain.
 * - It answers `gui::View3D`, so a command reaches the picture through the view's `viewer()` and asks for a frame
 *   without knowing a control type.
 *
 * Like the other plugin-private classes, it declares here and implements in `SceneRenderView.cpp`; the GUI suite
 * compiles that file (it globs the plugin's `src/`), so a case drives the same code the plugin registers.
 */
class SceneRenderView final : public vn::appfw::gui::DocumentView,
                              public vn::appfw::gui::View3D,
                              public vn::appfw::gui::SelectionDomains,
                              public vn::appfw::gui::SelectionSummary {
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
    explicit SceneRenderView(RoboticsDocument& document);

    ~SceneRenderView() override;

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
     * @brief The active selection domain (what a plain click selects).
     *
     * @return `Object` or `Link`.
     */
    SelectionDomain activeDomain() const noexcept
    {
        return selection_.activeDomain();
    }

    /**
     * @brief The selected objects in ascending identity order.
     *
     * @return The object-domain set; empty when a link or nothing is selected.
     */
    std::span<const ObjectKey> selectedObjects() const noexcept
    {
        return selection_.selectedObjects();
    }

    /**
     * @brief The selected links in ascending address order.
     *
     * @return The link-domain set; empty when an object or nothing is selected.
     */
    std::span<const LinkAddress> selectedLinks() const noexcept
    {
        return selection_.selectedLinks();
    }

    /**
     * @brief The object the current selection names, when it names exactly one subject.
     *
     * @details
     * - A single selected object answers that object; a single selected link answers its owning device. Several
     *   selected items answer null: the singular accessor never picks an arbitrary one among them.
     *
     * @return The object or owning device; borrowed from the document, null when nothing or several items are selected.
     */
    vn::rptr<const vn::robotics::workcell::SceneObject> selectedObject() const
    {
        const std::span<const ObjectKey> objects = selection_.selectedObjects();
        if (objects.size() == 1u) {
            return objects.front();
        }
        const std::span<const LinkAddress> links = selection_.selectedLinks();
        if (objects.empty() && links.size() == 1u) {
            return links.front().device;
        }
        return nullptr;
    }

    /**
     * @brief The selected link index, when the selection names exactly one link.
     *
     * @return The index into `Device::links()`, or `kNoLink` when an object or nothing (or several items) is selected.
     */
    std::uint32_t selectedLink() const
    {
        const std::span<const LinkAddress> links = selection_.selectedLinks();
        return links.size() == 1u ? links.front().index : kNoLink;
    }

    /**
     * @brief Applies one selection mode to one object when it is part of the current build.
     *
     * @details
     * - An object that is not part of the current build is a no-op: the selection only names what is drawn. Clearing
     *   is explicit through `clearSelection()`, never a side effect of a stale key.
     *
     * @param object The object to select; must not be null and must be part of the current build.
     * @param mode   Selection mode; defaults to replacing the selection.
     */
    void selectObject(vn::rptr<const vn::robotics::workcell::SceneObject> object,
                      SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Applies one selection mode to one link when the device and link index are part of the current build.
     *
     * @details
     * - Selecting a link addresses the `Link` domain: `Replace`/`Add`/`Toggle` clear the whole-object selection and make
     *   `Link` active; `Remove` deletes from the link set only. A stale device or index is a no-op.
     *
     * @param object The device the link belongs to; must be part of the current build.
     * @param link   The index into `Device::links()`.
     * @param mode   Selection mode; defaults to replacing the selection.
     */
    void selectLink(vn::rptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link,
                    SelectionMode mode = SelectionMode::Replace);

    /**
     * @brief Switches the active typed selection domain and applies the domain-exclusivity rule.
     *
     * @param domain New active selection domain.
     */
    void setActiveDomain(SelectionDomain domain);

    /**
     * @brief Clears every selection fact (objects and links) and returns every highlighted leaf's own material.
     */
    void clearSelection();

    /// Fired once after any selection fact changes (domain, object set or link set).
    vn::Signal<SceneRenderView&> selectionChanged;

    /**
     * @brief Returns this view's ordered offered selection-domain options (borrowed for the view's lifetime).
     *
     * @return The ordered option table `object`/`link`.
     */
    std::span<const vn::appfw::gui::SelectionDomainOption> selectionDomains() const override
    {
        return selection_domain_options_;
    }

    /**
     * @brief Returns the offered active selection-domain id.
     *
     * @return `object` or `link`.
     */
    vn::String activeSelectionDomain() const override;

    /**
     * @brief Switches to one offered selection domain by its stable option id.
     *
     * @param id Offered option id (`object`, `link`).
     * @return true when @p id is offered and active; false for an empty or unknown id.
     */
    bool setActiveSelectionDomain(const vn::String& id) override;

    /**
     * @brief Returns the active domain's localized selection summary for the status bar.
     *
     * @details
     * - One selected object reads as its name; one selected link reads as the link's name; several read as a
     *   singular/plural count template (`3 objects` / `3 links`). Empty when nothing is selected in the active domain.
     *
     * @return Translated display summary, or an empty string.
     */
    vn::String selectionSummary() const override;

    /**
     * @brief Shows or hides one object and its subtree.
     *
     * @details
     * - Visibility is view state: it never dirties the document and survives a rebuild for an object that still exists.
     *
     * @param object  The object to show or hide.
     * @param visible false hides the object and everything mounted on it.
     */
    void setObjectVisible(vn::rptr<const vn::robotics::workcell::SceneObject> object, bool visible);

    /**
     * @brief Whether this object is drawn (an ancestor's flag is not folded in; the picture applies the gate).
     *
     * @param object The object to ask about.
     * @return true when the object is not hidden by this view.
     */
    bool isObjectVisible(vn::rptr<const vn::robotics::workcell::SceneObject> object) const
    {
        return !hidden_.contains(object);
    }

    /**
     * @brief Aims the camera at one object's box.
     *
     * @param object The object to frame.
     * @return true when the object is drawn and the camera was re-aimed.
     */
    bool frameObject(vn::rptr<const vn::robotics::workcell::SceneObject> object);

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
    std::size_t objectCount() const;

    /**
     * @brief How many geometry leaves this build holds.
     *
     * @return The leaf count (one per converted visual).
     */
    std::size_t geometryCount() const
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
    bool objectBounds(vn::rptr<const vn::robotics::workcell::SceneObject> object, vn::geom::spatial::Aabbd& box) const;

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
     * @brief Turns one hit into a selection key and applies it in the active domain.
     *
     * @details
     * - `Object` selects the hit leaf's owning object; `Link` selects the hit link when the owner has one (a device)
     *   and falls back to the whole object otherwise (a rigid body has no link).
     *
     * @param hit The scene hit at the cursor; `hit.geometry == nullptr` means the click landed on nothing.
     */
    void selectAt(const vn::graphics::RayIntersectionResult& hit);

    /**
     * @brief Applies one selection state change: highlight, public signal, ability event and summary.
     *
     * @param change      What the selection state changed.
     * @param render_frame Whether a content change asks the control for a frame.
     */
    void applySelectionChange(const SelectionChange& change, bool render_frame = true);

    /**
     * @brief Emits the public selection signal, the active-domain ability event and the summary change.
     *
     * @param change What the selection state changed.
     */
    void emitSelectionChange(const SelectionChange& change);

    /**
     * @brief Recomputes `selectionSummary()` and fires `selectionSummaryChanged` only when the text changed.
     */
    void updateSelectionSummary();

    /**
     * @brief Rebuilds every highlighted leaf from the current selection.
     *
     * @details
     * - Object selections cover every leaf of that object (not its mounted child objects); link selections cover only
     *   the leaves whose address names that link.
     */
    void refreshHighlights();

    /**
     * @brief Returns every highlighted leaf's own material and forgets the highlight.
     */
    void removeHighlight();

    /**
     * @brief Answers the highlight material, creating it once.
     *
     * @return The shared highlight material; never null.
     */
    vn::sptr<vn::graphics::Material> ensureHighlightMaterial();

    /**
     * @brief Handles product key chords while the view is active.
     *
     * @details
     * - Bare 1/2 (top row or numpad) switch the active selection domain through the ordered option table.
     *
     * @param event Key event.
     * @return true when consumed.
     */
    bool handleKey(const vn::windowing::KeyEvent& event);

    /**
     * @brief Index of an object in the current source.
     *
     * @param object The object to find.
     * @return Its index, or `kNoObject`.
     */
    std::size_t indexOf(vn::rptr<const vn::robotics::workcell::SceneObject> object) const;

    /// One offered selection domain: its stable option id, the product domain it activates and its picker icon.
    struct SelectionDomainSpec
    {
        const char8_t* id;
        SelectionDomain domain;
        const char8_t* icon;
    };

    /// The view's one ordered option table: the option vector, keyboard order and id lookup all derive from this.
    inline static constexpr SelectionDomainSpec kSelectionDomainSpecs[] = {
        { u8"object", SelectionDomain::Object, u8":/robotstudio/icons/select_object.svg" },
        { u8"link", SelectionDomain::Link, u8":/robotstudio/icons/select_link.svg" },
    };

    /// Maps an offered option id to the product domain, or nullopt for empty/unknown ids.
    static std::optional<SelectionDomain> domainForOptionId(const vn::String& id);

    /// Maps a product domain to its offered option id.
    static vn::String optionIdForDomain(SelectionDomain domain);

    /// Returns the translated label of an offered domain.
    static vn::String optionLabelForDomain(SelectionDomain domain);

    /// Maps a digit key to a zero-based option index, or -1 for a non-digit.
    static int digitOptionIndex(vn::windowing::KeyCode code) noexcept;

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
    static void applyDefaultMaterials(vn::graphics::Node& node, const vn::sptr<vn::graphics::Material>& shared);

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
    vn::sptr<vn::graphics::SceneView> view_;
    /// Whether the camera has been aimed at the content once.
    bool fitted_{ false };
    /// The source the current build was made from; the build's address tables are indices into its object list.
    SceneSource source_;
    /// What the source became: the node tree, the pick table and the nodes a pose writes.
    SceneBuild build_;
    /// Objects this view hides: view state, kept by identity across a rebuild.
    std::unordered_set<const vn::robotics::workcell::SceneObject*> hidden_;
    /// View selection state: active domain, object set and link set, pruned by each rebuild.
    SceneSelection selection_;
    /// The view's one ordered offered selection-domain option table.
    std::vector<vn::appfw::gui::SelectionDomainOption> selection_domain_options_;
    /// Last summary announced through `selectionSummaryChanged`.
    vn::String selection_summary_cache_;
    /// The leaves currently showing the highlight material (borrowed from the build), with the material each one had.
    std::vector<std::pair<vn::graphics::Geometry*, vn::graphics::MaterialBinding>> highlighted_;
    /// The highlight material, created on the first selection.
    vn::sptr<vn::graphics::Material> highlight_;
};

/**
 * @brief The view factory, registered for both robot document type ids.
 *
 * - The host looks a view up by the document's type id, so the document it hands over SHOULD be a `RoboticsDocument`;
 *   a document that is not one yields null, and the host reports that the factory refused the document.
 * - Every call builds a NEW view with its own render control: one document, one view, its own resources.
 *
 * @param document The document to present.
 * @return The new view, held by the caller through the returned pointer; empty when the document is not a
 *         `RoboticsDocument`.
 */
std::unique_ptr<vn::appfw::gui::DocumentView> createSceneRenderView(vn::appfw::Document& document);

} // namespace robotstudio

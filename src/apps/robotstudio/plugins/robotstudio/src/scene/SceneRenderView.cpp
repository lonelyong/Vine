#include "SceneRenderView.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QString>
#include <QWidget>

#include <QVBoxLayout>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/Icon.hpp>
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
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "SceneBuild.hpp"
#include "SceneSelection.hpp"

namespace robotstudio
{

namespace
{

/// Formats a selected count through a singular/plural template carrying `%1`; empty when nothing is selected.
vn::String selectionCountText(const std::size_t count, const vn::String& singular_template,
                              const vn::String& plural_template)
{
    if (count == 0u) {
        return {};
    }
    const vn::String& pattern = count == 1u ? singular_template : plural_template;
    const QString     text =
      QString::fromUtf8(reinterpret_cast<const char*>(pattern.data()), static_cast<int>(pattern.size()))
        .arg(static_cast<qulonglong>(count));
    return vn::String::fromUtf8(text.toUtf8().constData());
}

} // namespace

void RobotPickTool::onActivate(vn::graphics::ToolContext& context)
{
    context_ = &context; // valid for the whole activation; this class borrows it and keeps nothing from it
}

void RobotPickTool::onDeactivate()
{
    context_ = nullptr;
}

RobotPickTool::Claim RobotPickTool::onPress(const vn::windowing::MouseEvent& event)
{
    // The left button arms one click; every other button belongs to navigation or the window.
    return event.button == vn::windowing::MouseButton::Left ? Claim::OnRelease : Claim::None;
}

void RobotPickTool::onMove(const vn::windowing::MouseEvent& event)
{
    (void)event; // no hover feedback; while a press is armed the move belongs to navigation
}

void RobotPickTool::onRelease(const vn::windowing::MouseEvent& event)
{
    if (context_ == nullptr || !on_click_) {
        return;
    }
    // Every visible layer is pickable: this view draws no overlay geometry, so there is nothing to exclude.
    on_click_(context_->picker().pick(event.x, event.y));
}

bool RobotPickTool::onKey(const vn::windowing::KeyEvent& event)
{
    return on_key_ && on_key_(event);
}

void RobotPickTool::onCancel(CancelReason reason)
{
    (void)reason; // a press changes nothing, so a cancelled gesture has nothing to undo
}

SceneRenderView::SceneRenderView(RoboticsDocument& document)
  : DocumentView(document, new QWidget())
  , document_(&document)
  , pick_tool_(std::make_unique<RobotPickTool>(
      [this](const vn::graphics::RayIntersectionResult& hit) { selectAt(hit); },
      [this](const vn::windowing::KeyEvent& event) { return handleKey(event); }))
{
    for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
        selection_domain_options_.push_back(vn::appfw::gui::SelectionDomainOption{
          vn::String(spec.id), optionLabelForDomain(spec.domain), vn::appfw::gui::Icon(vn::String(spec.icon)) });
    }

    // The view's own render control fills the view's widget and lives exactly as long as the view.
    control_     = new vn::appfw::gui::RenderControl();
    auto* layout = new QVBoxLayout(impl<QWidget>());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(control_->impl<QWidget>());

    // THE PICTURE HAS ITS HUD READOUTS: the corner orientation gizmo, the interactive ViewCube and the frame rate are
    // RECIPE facts (`gizmo_overlay` / `view_cube_overlay` / `stats_overlay` - whether the area HAS them), and the
    // style's defaults (`show_gizmo` / `show_view_cube` / `show_stats`) are what shows them. Stated here - construction
    // gives a host the window before the first attach (see RenderControl) - so the first frame is already drawn with all.
    vn::appfw::gui::PipelineRecipe recipe = control_->viewerOptions().recipe;
    recipe.gizmo_overlay                  = true;
    recipe.stats_overlay                  = true;
    recipe.view_cube_overlay              = true;
    (void)control_->setRecipe(recipe);

    // A content change invalidates the whole build: the subtree, the address tables and every pointer in them.
    content_connection_ = document_->changed.connect([this](vn::appfw::ContentDocument&) { onContentChanged(); });
    // A pose change does not: the same nodes move, and re-writing their transforms is the whole refresh.
    pose_connection_ = document_->poseChanged.connect([this](RoboticsDocument&) { onPoseChanged(); });
}

SceneRenderView::~SceneRenderView()
{
    // The tool is only LOANED to the input router: take it back before the view goes, while the tool, the callback
    // and the view are all still whole (a destructor never runs client code).
    if (view_ != nullptr) {
        view_->deactivateTool();
    }
}

void SceneRenderView::activate()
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

void SceneRenderView::deactivate()
{
    // A switch is a focus loss for this picture; the scene, the camera, the selection and the visibility stay.
    if (view_ != nullptr) {
        view_->cancelGesture(vn::graphics::Tool::CancelReason::FocusLost);
    }
}

void SceneRenderView::selectObject(vn::rptr<const vn::robotics::workcell::SceneObject> object, const SelectionMode mode)
{
    if (object == nullptr) {
        return;
    }
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return; // an object outside the current build is not a selectable key
    }
    applySelectionChange(selection_.selectObject(object, mode));
}

void SceneRenderView::selectLink(vn::rptr<const vn::robotics::workcell::SceneObject> object, const std::uint32_t link,
                                 const SelectionMode mode)
{
    const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object);
    const std::size_t index = object != nullptr ? indexOf(object) : kNoObject;
    if (device == nullptr || index == kNoObject || build_.object_nodes[index] == nullptr) {
        return;
    }
    const auto links = device->links();
    if (link >= links.size() || links[link] == nullptr) {
        return;
    }
    applySelectionChange(selection_.selectLink(LinkAddress{ device, link }, mode));
}

void SceneRenderView::setActiveDomain(const SelectionDomain domain)
{
    applySelectionChange(selection_.setActiveDomain(domain));
}

void SceneRenderView::clearSelection()
{
    applySelectionChange(selection_.clearAll());
}

vn::String SceneRenderView::activeSelectionDomain() const
{
    return optionIdForDomain(selection_.activeDomain());
}

bool SceneRenderView::setActiveSelectionDomain(const vn::String& id)
{
    const std::optional<SelectionDomain> domain = domainForOptionId(id);
    if (!domain.has_value()) {
        return false;
    }
    setActiveDomain(*domain);
    return true;
}

vn::String SceneRenderView::selectionSummary() const
{
    if (document_ == nullptr) {
        return {};
    }
    switch (selection_.activeDomain()) {
        case SelectionDomain::Object: {
            const std::span<const ObjectKey> objects = selection_.selectedObjects();
            if (objects.empty()) {
                return {};
            }
            if (objects.size() == 1u) {
                const auto* object = objects.front();
                if (object == nullptr) {
                    return {};
                }
                const vn::String& name = object->name();
                return name.empty() ? vn::appfw::translate(u8"robotstudio", u8"(unnamed object)") : name;
            }
            return selectionCountText(objects.size(), vn::appfw::translate(u8"robotstudio", u8"%1 object"),
                                      vn::appfw::translate(u8"robotstudio", u8"%1 objects"));
        }
        case SelectionDomain::Link: {
            const std::span<const LinkAddress> links = selection_.selectedLinks();
            if (links.empty()) {
                return {};
            }
            if (links.size() == 1u) {
                const LinkAddress& link = links.front();
                if (link.device == nullptr) {
                    return {};
                }
                const auto device_links = link.device->links();
                if (link.index >= device_links.size() || device_links[link.index] == nullptr) {
                    return {};
                }
                const vn::String& name = device_links[link.index]->name();
                return name.empty() ? vn::appfw::translate(u8"robotstudio", u8"(unnamed link)") : name;
            }
            return selectionCountText(links.size(), vn::appfw::translate(u8"robotstudio", u8"%1 link"),
                                      vn::appfw::translate(u8"robotstudio", u8"%1 links"));
        }
    }
    return {};
}

void SceneRenderView::applySelectionChange(const SelectionChange& change, const bool render_frame)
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

void SceneRenderView::emitSelectionChange(const SelectionChange& change)
{
    if (!change.any()) {
        return;
    }
    selectionChanged.trigger(*this);
    if (change.activeDomainChanged()) {
        vn::EventArgs args;
        activeSelectionDomainChanged.trigger(*this, args);
    }
    updateSelectionSummary();
}

void SceneRenderView::updateSelectionSummary()
{
    vn::String summary = selectionSummary();
    if (summary == selection_summary_cache_) {
        return;
    }
    selection_summary_cache_ = std::move(summary);
    vn::EventArgs args;
    selectionSummaryChanged.trigger(*this, args);
}

void SceneRenderView::refreshHighlights()
{
    removeHighlight();

    const auto highlight_leaf = [this](const SceneBuild::Leaf& leaf) {
        if (leaf.geometry == nullptr) {
            return;
        }
        highlighted_.emplace_back(leaf.geometry, leaf.geometry->material());
        leaf.geometry->setMaterial(ensureHighlightMaterial());
    };

    for (const ObjectKey object : selection_.selectedObjects()) {
        const std::size_t index = indexOf(object);
        if (index == kNoObject || build_.object_nodes[index] == nullptr) {
            continue;
        }
        for (const auto& [geometry, leaf] : build_.leaves) {
            (void)geometry;
            if (leaf.address.object == index) {
                highlight_leaf(leaf);
            }
        }
    }

    for (const LinkAddress& link : selection_.selectedLinks()) {
        const std::size_t index = indexOf(link.device);
        if (index == kNoObject || build_.object_nodes[index] == nullptr) {
            continue;
        }
        for (const auto& [geometry, leaf] : build_.leaves) {
            (void)geometry;
            if (leaf.address.object == index && leaf.address.link == link.index) {
                highlight_leaf(leaf);
            }
        }
    }
}

void SceneRenderView::removeHighlight()
{
    // Each leaf gets its OWN material back (not an equal copy): the material is the content's fact, the view only
    // borrowed it for the highlight. The build owns the geometry until removeHighlight runs before any rebuild.
    for (auto& [geometry, original] : highlighted_) {
        if (geometry != nullptr) {
            geometry->setMaterial(std::move(original));
        }
    }
    highlighted_.clear();
}

vn::sptr<vn::graphics::Material> SceneRenderView::ensureHighlightMaterial()
{
    if (highlight_ == nullptr) {
        highlight_ = vn::make_shared<vn::graphics::Material>();
        highlight_->setBaseColor(vn::Colorf(1.0f, 0.55f, 0.12f, 1.0f));
        highlight_->setRoughness(0.333f);
    }
    return highlight_;
}

bool SceneRenderView::handleKey(const vn::windowing::KeyEvent& event)
{
    if (!event.pressed || event.repeat || event.modifiers != vn::windowing::ModifierKey::None) {
        return false;
    }
    const int option_index = digitOptionIndex(event.code);
    if (option_index < 0 || static_cast<std::size_t>(option_index) >= selection_domain_options_.size()) {
        return false;
    }
    return setActiveSelectionDomain(selection_domain_options_[static_cast<std::size_t>(option_index)].id);
}

std::optional<SelectionDomain> SceneRenderView::domainForOptionId(const vn::String& id)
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

vn::String SceneRenderView::optionIdForDomain(const SelectionDomain domain)
{
    for (const SelectionDomainSpec& spec : kSelectionDomainSpecs) {
        if (spec.domain == domain) {
            return vn::String(spec.id);
        }
    }
    return {};
}

vn::String SceneRenderView::optionLabelForDomain(const SelectionDomain domain)
{
    switch (domain) {
        case SelectionDomain::Object:
            return vn::appfw::translate(u8"robotstudio", u8"Object");
        case SelectionDomain::Link:
            return vn::appfw::translate(u8"robotstudio", u8"Link");
    }
    return {};
}

int SceneRenderView::digitOptionIndex(const vn::windowing::KeyCode code) noexcept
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

void SceneRenderView::setObjectVisible(vn::rptr<const vn::robotics::workcell::SceneObject> object, const bool visible)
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

bool SceneRenderView::frameObject(vn::rptr<const vn::robotics::workcell::SceneObject> object)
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

bool SceneRenderView::frameSelection()
{
    const auto object = selectedObject();
    return object != nullptr && frameObject(object);
}

std::size_t SceneRenderView::objectCount() const
{
    std::size_t count = 0;
    for (const auto& node : build_.object_nodes) {
        if (node != nullptr) {
            ++count;
        }
    }
    return count;
}

bool SceneRenderView::objectBounds(vn::rptr<const vn::robotics::workcell::SceneObject> object,
                                   vn::geom::spatial::Aabbd& box) const
{
    const std::size_t index = indexOf(object);
    if (index == kNoObject || build_.object_nodes[index] == nullptr) {
        return false;
    }
    box = build_.object_nodes[index]->boundingBox();
    return box.isValid();
}

void SceneRenderView::buildScene()
{
    source_ = document_->sceneSource();

    // The scene must be the one the control's view owns: the surface created its single SceneView up front, and a tree
    // attached to a different one would never reach the screen.
    if (control_ == nullptr) {
        return;
    }
    view_ = control_->view();
    if (view_ == nullptr) {
        return;
    }

    // Clicks and product keys come back to this view; navigation is untouched (an unclaimed press still reaches the
    // orbit manipulator).
    view_->activateTool(pick_tool_.get());

    build_ = sceneFromSource(source_);

    // A visual that states no material gets the view's fallback (one object, shared), so a file without materials does
    // not draw as the engine's default white.
    if (build_.root != nullptr) {
        auto fallback = vn::make_shared<vn::graphics::Material>();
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

    // Selection keys name document addresses, so a content rebuild drops what the source no longer draws. The
    // surviving selection is re-highlighted on the new leaves.
    const SelectionChange selection_change = selection_.prune(
      [this](const ObjectKey object) {
          const std::size_t index = indexOf(object);
          return index != kNoObject && build_.object_nodes[index] != nullptr;
      },
      [this](const LinkAddress& link) {
          if (link.device == nullptr) {
              return false;
          }
          const std::size_t index = indexOf(link.device);
          if (index == kNoObject || build_.object_nodes[index] == nullptr) {
              return false;
          }
          const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(link.device);
          if (device == nullptr) {
              return false;
          }
          const auto links = device->links();
          return link.index < links.size() && links[link.index] != nullptr;
      });
    refreshHighlights();
    if (selection_change.any()) {
        emitSelectionChange(selection_change);
    }
    else {
        // A surviving selection may still have been renamed by the content change; the readout follows its text.
        updateSelectionSummary();
    }
}

void SceneRenderView::onContentChanged()
{
    if (view_ != nullptr) {
        // The geometry the running gesture aimed at is about to be released: end the gesture, commit nothing.
        view_->cancelGesture(vn::graphics::Tool::CancelReason::ContentChanged);
        if (auto scene = view_->scene()) {
            scene->setRoot(vn::sptr<vn::graphics::Node>{});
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

void SceneRenderView::onPoseChanged()
{
    if (view_ == nullptr || source_.state == nullptr) {
        return; // never shown: the next activate() builds from the state as it is
    }
    reposeScene(build_, *source_.state);
    control_->renderFrame();
}

void SceneRenderView::selectAt(const vn::graphics::RayIntersectionResult& hit)
{
    if (view_ == nullptr) {
        return;
    }
    if (!hit.hit || hit.geometry == nullptr) {
        clearSelection();
        return;
    }
    const auto found = build_.leaves.find(hit.geometry.get());
    if (found == build_.leaves.end()) {
        clearSelection();
        return;
    }
    const SceneBuild::LeafEntry& entry = found->second.address;
    if (entry.object >= source_.objects.size()) {
        clearSelection();
        return;
    }
    const vn::rptr<const vn::robotics::workcell::SceneObject> object = source_.objects[entry.object];
    if (object == nullptr || build_.object_nodes[entry.object] == nullptr) {
        clearSelection();
        return;
    }
    if (selection_.activeDomain() == SelectionDomain::Link && entry.link != kNoLink) {
        selectLink(object, entry.link);
    }
    else {
        selectObject(object);
    }
}

std::size_t SceneRenderView::indexOf(vn::rptr<const vn::robotics::workcell::SceneObject> object) const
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

void SceneRenderView::addLighting(vn::graphics::Scene& scene)
{
    if (scene.hasLights()) {
        return; // the scene is this view's own, but building is retried until the control is laid out: light once
    }
    scene.addLighting(vn::graphics::LightRig::studio().castShadow());
}

void SceneRenderView::applyDefaultMaterials(vn::graphics::Node& node,
                                            const vn::sptr<vn::graphics::Material>& shared)
{
    if (auto* geometry = dynamic_cast<vn::graphics::Geometry*>(&node)) {
        if (geometry->material().empty()) {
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

void SceneRenderView::addRootFrame(vn::graphics::Group& root)
{
    vn::graphics::AxesStyle style;
    style.length = kRootFrameLength;
    vn::sptr<vn::graphics::Geometry> marker = vn::graphics::makeAxesMarker(style);
    marker->setName(vn::String(kRootFrameMarkerName));
    root.addChild(std::move(marker));
}

std::unique_ptr<vn::appfw::gui::DocumentView> createSceneRenderView(vn::appfw::Document& document)
{
    auto* robot_document = dynamic_cast<RoboticsDocument*>(&document);
    if (robot_document == nullptr) {
        return nullptr;
    }
    return std::make_unique<SceneRenderView>(*robot_document);
}

} // namespace robotstudio

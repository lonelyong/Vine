#include <vine/appfw/gui/DockPanel.hpp>

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>
#include <DockingPaneTabbedContainer.h>

#include <vine/logging/Log.hpp>

#include "ControlData.hpp"
#include "Convert.hpp"
#include "DockPanelRequest.hpp"
#include "DockPlacement.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(DockPanel, Control)

// Helper to access protected members of DockingPaneContainer.
//
// Residual cost, on purpose: the library exposes no public rename, so a panel's title and id are pushed through a cast to
// a derived type - well-formed on every implementation this tree builds for, not promised by the standard. It is confined
// to this adapter; a public setter in DockingPanes would retire it.
struct DPC : DockingPaneContainer {
    static void setContainerName(DockingPaneContainer* c, const QString& n)
    {
        reinterpret_cast<DPC*>(c)->setName(n);
    }

    static void setContainerId(DockingPaneContainer* c, const QString& i)
    {
        reinterpret_cast<DPC*>(c)->setId(i);
    }
};

using itype = DockingPaneContainer;

struct DockPanel::Impl : public ControlData {
    /// Closable by default, the same default the pane has: a panel that says nothing keeps its X.
    DockFeatures features = DockFeatures::All;
    String       title;
    String       id;
    UIElement*   content  = nullptr;
    bool         attached = false; ///< Set by attach(); the id can no longer change after this.
    /// The side the pane was on when it left the dock tree, and where restore() docks it back. It belongs to the
    /// panel, not to the widget: it describes the panel and outlives every state change.
    DockAreas home_area = DockAreas::None;
    EventArgs visibility_args;
};

DockPanel::DockPanel()
  : Control(new Impl(), nullptr)
{}

DockPanel::~DockPanel()
{
    // UIElement::~UIElement() deletes d (Impl)
}

inline auto DockPanel::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto DockPanel::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

bool DockPanel::CloseRequest::answer(DockingPaneContainer* container)
{
    auto* panel = static_cast<DockPanel*>(container->userData());
    if (panel == nullptr) {
        return true; // no panel behind this pane: the library may close it
    }

    panel->serveCloseRequest();
    return false; // the panel owns the decision - it collapsed, or it vetoed
}

void DockPanel::serveCloseRequest()
{
    if (!onClosing()) {
        return; // veto: the pane is exactly as it was
    }

    // CLOSING A PANEL HIDES IT. The library's own close would hide the pane as well, but it would take the pane out of
    // every bookkeeping table the window asks (a tab child is removed from its group), and no surface could tell the
    // difference between "closed" and "collapsed". The panel answers first - a subclass may still veto - and then
    // collapses itself, so the pane keeps its identity, its content and its side.
    collapse();
}

bool DockPanel::onClosing()
{
    return true; // default: allow close
}

void DockPanel::setFeatures(DockFeatures f)
{
    dptr()->features = f;
    auto* c          = impl<itype>();
    if (c)
        c->setClosable(testFlag(f, DockFeatures::Closable));
}

DockFeatures DockPanel::features() const
{
    return dptr()->features;
}

void DockPanel::setTitle(const String& t)
{
    dptr()->title = t;
    // A panel has ONE name: UIElement::name() is the inherited spelling of the same label, so it mirrors this one instead
    // of holding a second string that nothing displays.
    UIElement::setName(t);
    auto* c = impl<itype>();
    if (c)
        DPC::setContainerName(c, Convert::toQString(t));
}

String DockPanel::title() const
{
    return dptr()->title;
}

void DockPanel::setName(const String& n)
{
    setTitle(n);
}

void DockPanel::setId(const String& i)
{
    if (dptr()->attached && i != dptr()->id) {
        VN_LOGW("DockPanel::setId(): the id is fixed once the panel is registered");
        return;
    }

    dptr()->id = i;
    auto* c    = impl<itype>();
    if (c)
        DPC::setContainerId(c, Convert::toQString(i));
}

String DockPanel::id() const
{
    return dptr()->id;
}

void DockPanel::setContent(UIElement* c)
{
    if (c == nullptr) {
        return; // "keep the current content": the library needs a widget in the pane's layout
    }

    auto* pane = impl<itype>();
    if (pane == nullptr) {
        dptr()->content = c; // registered later: addDockPanel() hands it to the pane
        return;
    }

    // qobject_cast, not static_cast: a UIElement whose impl is not a QWidget must not be reinterpreted as one.
    auto* widget = qobject_cast<QWidget*>(c->impl());
    if (widget == nullptr) {
        VN_LOGW("DockPanel::setContent(): the element has no QWidget implementation; the content is unchanged");
        return;
    }

    auto* oldClient = pane->clientWidget();
    if (oldClient == widget) {
        dptr()->content = c; // the pane already shows it
        return;
    }

    if (state() == DockPanelState::Tabbed) {
        // A TAB MEMBER IS SHOWN BY ITS GROUP: what the window displays is the group's stack page, not the container the
        // pane owns. Swapping the client on the container alone would leave the tab on the old page while the new
        // content waited in a container nobody shows.
        auto* manager = pane->dockingManager();
        auto* group   = manager != nullptr ? tabGroupHolding(*manager, pane) : nullptr;
        if (group == nullptr || !group->replaceClientWidget(pane, widget)) {
            VN_LOGW("DockPanel::setContent(): the tab group does not hold this pane; the content is unchanged");
            return;
        }
    }
    else {
        pane->setClientWidget(widget);
    }

    // The pane owns what it shows: the previous client is dropped here, so a caller that handed a UIElement over must
    // not keep owning its impl (see the header).
    if (oldClient != nullptr) {
        oldClient->deleteLater();
    }
    dptr()->content = c;
}

raw_ptr<UIElement> DockPanel::content() const
{
    return dptr()->content;
}

void DockPanel::attach(UIObject* container)
{
    if (container == nullptr) {
        return;
    }

    // The manager created this object as a pane: the same downcast impl<itype>() makes everywhere else, kept here so
    // the public header never has to name the docking library's type.
    auto* pane = static_cast<DockingPaneContainer*>(container);

    // DockingPanes owns the container lifetime, and the wrapper has to die with it: attachImpl installs the destroyed
    // hook a detached wrapper (constructed with no impl) otherwise never gets (see UIElement).
    attachImpl(container, true);
    dptr()->attached = true;

    // Sync previously-set title, id and features
    if (!dptr()->title.empty())
        DPC::setContainerName(pane, Convert::toQString(dptr()->title));
    if (!dptr()->id.empty())
        DPC::setContainerId(pane, Convert::toQString(dptr()->id));
    pane->setClosable(testFlag(dptr()->features, DockFeatures::Closable));

    // The pane and the wrapper now name each other, and the pane's close REQUESTS arrive here. Install both here
    // rather than at the call site: one function says "this wrapper speaks for that pane".
    pane->setUserData(this);
    pane->setCloseCallback(&CloseRequest::answer);
}

DockPanelState DockPanel::state() const
{
    auto* c = impl<itype>();
    if (c == nullptr) {
        return DockPanelState::Detached;
    }

    switch (c->state()) {
    case DockingPaneBase::Docked: return DockPanelState::Docked;
    case DockingPaneBase::Tabbed: return DockPanelState::Tabbed;
    case DockingPaneBase::Floating: return DockPanelState::Floating;
    case DockingPaneBase::Pinned: return DockPanelState::Pinned;
    default: return DockPanelState::Collapsed; // Hidden: out of the dock tree, still a panel
    }
}

bool DockPanel::isDocked() const
{
    return state() == DockPanelState::Docked;
}

bool DockPanel::isTabbed() const
{
    return state() == DockPanelState::Tabbed;
}

bool DockPanel::isCollapsed() const
{
    return state() == DockPanelState::Collapsed;
}

bool DockPanel::isPinned() const
{
    return state() == DockPanelState::Pinned;
}

bool DockPanel::isFloating() const
{
    return state() == DockPanelState::Floating;
}

bool DockPanel::isOnScreen() const
{
    switch (state()) {
    case DockPanelState::Docked:
    case DockPanelState::Tabbed:
    case DockPanelState::Floating: return true;
    default: return false;
    }
}

void DockPanel::announceVisibility()
{
    visibilityChanged.trigger(*this, dptr()->visibility_args);
}

DockAreas DockPanel::dockArea() const
{
    switch (state()) {
    case DockPanelState::Floating:
        // A floating pane has a position, not a side; isOnScreen() carries "it is showing".
        return DockAreas::None;
    case DockPanelState::Docked:
    case DockPanelState::Tabbed:
    {
        // The live tree is the answer, so a pane the user dragged to another side reports where it IS, and a tab child
        // reports its group's side - the same fact dockNeighbourFor() asks of a neighbour.
        auto* c = impl<itype>();
        if (auto* manager = c->dockingManager()) {
            const DockAreas live = dockAreaFor(manager->dockPositionOf(c));
            if (live != DockAreas::None) {
                return live;
            }
        }
        return dptr()->home_area;
    }
    default:
        // Collapsed (or pinned): it occupies no side, but it still HAS one - restore() docks it back there, so the
        // answer names where it will return instead of None, a fact isOnScreen() already carries.
        return dptr()->home_area;
    }
}

void DockPanel::rememberSide()
{
    auto* c = impl<itype>();
    if (c == nullptr) {
        return;
    }

    auto* manager = c->dockingManager();
    if (manager == nullptr) {
        return;
    }

    // Only a pane still in the tree has a side to record; one that already left keeps the side it left from. This runs
    // before every detachment, because after it the library can no longer answer.
    const DockAreas live = dockAreaFor(manager->dockPositionOf(c));
    if (live != DockAreas::None) {
        dptr()->home_area = live;
    }
}

void DockPanel::setFloating(bool floating)
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (floating) {
        if (c->state() != DockingPaneBase::Floating) {
            // Remember where the pane sits now: a user may have dragged it to another side, and docking back must
            // return it to that side.
            rememberSide();

            // Really float: detach from the dock tree (which frees the space for the remaining panes) and keep the
            // current position. floatPane(QPoint) records the global position before detaching and restores it
            // afterwards; a manual closePane() would leave the pane at its old parent-relative coordinates.
            //
            // A tab member can only leave its group through the group's close path, which asks the close request hook -
            // so the hook is off while this command runs. Dragging a tab out into a window is not a close request, and a
            // save prompt or a veto here would leave the pane floating AND still listed in its group.
            MutedCloseRequest mute(c);
            c->floatPane(QPoint(0, 0));
        }
    }
    else if (c->state() == DockingPaneBase::Floating) {
        // Dock back to the frame, using the side it came from, and rejoin the tab group that side holds now.
        if (auto* manager = c->dockingManager()) {
            dockIntoGroup(*manager, c, dptr()->home_area);
        }
    }

    announceVisibility();
}

void DockPanel::pin()
{
    auto* c = impl<itype>();
    if (!c)
        return;

    // Only a pane that owns its splitter can become a strip button: the auto-hide button is created from the splitter
    // the pane leaves, so a tab child (which lives in its group's stack) has none to leave. Asking is honest, doing it
    // silently is not.
    if (state() != DockPanelState::Docked) {
        return;
    }

    // Keep the side for later: dockArea() answers from it while the pane is pinned, and restore() needs it.
    rememberSide();

    // Real auto-hide: pull the pane out of the dock tree and create the strip button (same path as the title-bar pin
    // button).
    if (auto* manager = c->dockingManager())
        manager->hidePane(c);

    announceVisibility();
}

void DockPanel::unpin()
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (c->state() == DockingPaneBase::Pinned) {
        if (auto* mgr = c->dockingManager())
            mgr->unpinPane(c);
    }

    announceVisibility();
}

void DockPanel::collapse()
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (c->state() == DockingPaneBase::Hidden) {
        return;
    }

    if (auto* manager = c->dockingManager()) {
        // Remember the side while the pane is still in the dock tree, so restore() docks it back there.
        rememberSide();

        // closePane() takes the pane out of the tree: a docked pane is detached from its splitter, a floating one
        // hidden, a pinned one loses its strip button, and a tab child is removed from its group - the last of which
        // asks the close handler on the way. A collapse is a command, not a request, so the handler is off while it
        // runs; that is the rule the old re-entry flag only patched for one of the paths.
        {
            MutedCloseRequest mute(c);
            manager->closePane(c);
        }

        // closePane() sets the state but only hides a floating pane; a docked one is reparented away and a pinned one
        // is left inside its flyout, so the widget is hidden explicitly - a collapsed panel is invisible.
        c->hide();
    }

    announceVisibility();
}

void DockPanel::restore()
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (c->state() != DockingPaneBase::Hidden)
        return;

    auto* manager = c->dockingManager();
    if (!manager)
        return;

    // Dock back to the side it came from, rejoining the tab group that side holds now: the same rule and the same
    // function addDockPanel() uses, so a window restored panel by panel rebuilds the group it started with instead of
    // a stack of narrow splits. (The library's showPane(Hidden) would float the pane at an arbitrary position.)
    dockIntoGroup(*manager, c, dptr()->home_area);

    // A tab child lives in its group's stack: showing its container would pop the container out as a top-level window.
    if (c->state() != DockingPaneBase::Tabbed) {
        c->show();
    }

    announceVisibility();
}

void DockPanel::toggleVisibility()
{
    if (isPinned()) {
        unpin();
    }
    else if (isOnScreen()) {
        collapse();
    }
    else {
        restore();
    }
}

VN_APPFWGUI_NS_END

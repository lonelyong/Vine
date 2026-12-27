#include <vine/appfw/gui/DockPanel.hpp>

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>
#include <DockingPaneTabbedContainer.h>

#include <QSizePolicy>
#include <QWidget>

#include <vine/logging/Log.hpp>
#include <vine/appfw/gui/Icon.hpp>

#include "ControlData.hpp"
#include "Convert.hpp"
#include "DockPanelRequest.hpp"
#include "DockPlacement.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(DockPanel, Control)

/// The pane type this adapter speaks for; the public header never names it.
using Pane = DockingPaneContainer;

namespace
{

/**
 * @brief Makes a widget a dock panel's page: the dock layout owns the pane's extent, never the page's size hint.
 *
 * @details
 * - A pane is sized by its splitter and by the user's splitter drag, not by what it happens to show. Without this rule
 *   a content whose size hint or minimum size hint grows with its data (longer text, an expanded tree, a selection
 *   summary) pushes its own pane wider through the layout request the docking splitter obeys - the panel would jump
 *   while the document stays the same.
 * - `QSizePolicy::Ignored` on the page makes the pane's layout (and a tab group's QStackedWidget) ignore the page's
 *   size hints on both axes. An explicit minimumSize the content sets on its own root is still a deliberate floor, not
 *   a content-driven hint, and stays a Qt hard constraint.
 *
 * @param page Page widget handed to the pane; nullptr is ignored.
 */
void makeDockPage(QWidget* page)
{
    if (page == nullptr) {
        return;
    }
    page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
}

} // namespace

// Access to the pane's protected setters.
//
// Residual cost, on purpose: the library exposes no public rename, so a panel's title and id are pushed through a cast to
// a derived type - well-formed on every implementation this tree builds for, not promised by the standard. It is confined
// to this adapter; a public setter in DockingPanes would retire it.
struct PaneAccess : Pane {
    static void setContainerName(Pane* pane, const QString& name)
    {
        reinterpret_cast<PaneAccess*>(pane)->setName(name);
    }

    static void setContainerId(Pane* pane, const QString& id)
    {
        reinterpret_cast<PaneAccess*>(pane)->setId(id);
    }
};

struct DockPanel::Impl : public ControlData {
    /// Closable by default, the same default the pane has: a panel that says nothing keeps its X.
    DockFeatures features = DockFeatures::All;
    String       title;
    String       id;
    UIElement*   content  = nullptr;
    bool         attached = false; ///< Set by attach(); the id can no longer change after this.
    /// The side the pane was on when it left the dock tree, and where expand() docks it back. It belongs to the
    /// panel, not to the widget: it describes the panel and outlives every state change.
    DockAreas home_area = DockAreas::None;
    /// The picture a surface that names the panel shows (its ribbon toggle); null means the panel states none.
    Icon icon;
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
    if (auto* pane = impl<Pane>()) {
        pane->setClosable(testFlag(f, DockFeatures::Closable));
    }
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
    if (auto* pane = impl<Pane>()) {
        PaneAccess::setContainerName(pane, Convert::toQString(t));
    }
}

String DockPanel::title() const
{
    return dptr()->title;
}

void DockPanel::setIcon(const Icon& ic)
{
    dptr()->icon = ic;
}

Icon DockPanel::icon() const
{
    return dptr()->icon;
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
    if (auto* pane = impl<Pane>()) {
        PaneAccess::setContainerId(pane, Convert::toQString(i));
    }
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

    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        dptr()->content = c; // registered later: addPanel() hands it to the pane
        makeDockPage(qobject_cast<QWidget*>(c->impl()));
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
        if (group == nullptr) {
            VN_LOGW("DockPanel::setContent(): the tab group does not hold this pane; the content is unchanged");
            return;
        }
        makeDockPage(widget);
        if (!group->replaceClientWidget(pane, widget)) {
            VN_LOGW("DockPanel::setContent(): the tab group does not hold this pane; the content is unchanged");
            return;
        }
    }
    else {
        makeDockPage(widget);
        pane->setClientWidget(widget);
    }

    // The pane owns what it shows: the previous client is dropped here, so a caller that handed a UIElement over must
    // not keep owning its impl (see the header).
    if (oldClient != nullptr) {
        oldClient->deleteLater();
    }
    dptr()->content = c;
}

rptr<UIElement> DockPanel::content() const
{
    return dptr()->content;
}

void DockPanel::attach(UIObject* container)
{
    if (container == nullptr) {
        return;
    }

    // The manager created this object as a pane: the same impl<Pane>() the rest of this file uses, kept as a cast here
    // so the public header never has to name the docking library's type.
    auto* pane = static_cast<Pane*>(container);

    // DockingPanes owns the container lifetime, and the wrapper has to die with it: attachImpl installs the destroyed
    // hook a detached wrapper (constructed with no impl) otherwise never gets (see UIElement).
    attachImpl(container, true);
    dptr()->attached = true;

    // The pane mirrors what the host stated before registration: it was created with the title and id it read, and the
    // features have no creation parameter, so they are applied here.
    if (!dptr()->title.empty()) {
        PaneAccess::setContainerName(pane, Convert::toQString(dptr()->title));
    }
    if (!dptr()->id.empty()) {
        PaneAccess::setContainerId(pane, Convert::toQString(dptr()->id));
    }
    pane->setClosable(testFlag(dptr()->features, DockFeatures::Closable));

    // The client the pane was created with becomes a dock page now: its size hints must not drive the pane's extent.
    makeDockPage(pane->clientWidget());

    // The pane and the wrapper now name each other, and the pane's close REQUESTS arrive here. Install both here
    // rather than at the call site: one function says "this wrapper speaks for that pane".
    pane->setUserData(this);
    pane->setCloseCallback(&CloseRequest::answer);
}

DockPanelState DockPanel::state() const
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return DockPanelState::Detached;
    }

    switch (pane->state()) {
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

void DockPanel::announceOnScreen()
{
    EventArgs args;
    on_screen_changed.trigger(*this, args);
}

DockAreas DockPanel::liveSide() const
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return DockAreas::None;
    }

    auto* manager = pane->dockingManager();
    if (manager == nullptr) {
        return DockAreas::None;
    }

    // The live tree is the answer: a tab child resolves to its group's side, and a pane the user dragged to another
    // side reports where it IS.
    return dockAreaFor(manager->dockPositionOf(pane));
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
        const DockAreas live = liveSide();
        return live != DockAreas::None ? live : dptr()->home_area;
    }
    default:
        // Collapsed (or pinned): it occupies no side, but it still HAS one - expand() docks it back there, so the
        // answer names where it will return instead of None, a fact isOnScreen() already carries.
        return dptr()->home_area;
    }
}

void DockPanel::rememberSide()
{
    // Only a pane still in the tree has a side to record; one that already left keeps the side it left from. This runs
    // before every detachment, because after it the library can no longer answer.
    const DockAreas live = liveSide();
    if (live != DockAreas::None) {
        dptr()->home_area = live;
    }
}

void DockPanel::setFloating(bool floating)
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return;
    }

    if (floating) {
        if (pane->state() != DockingPaneBase::Floating) {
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
            MutedCloseRequest mute(pane);
            pane->floatPane(QPoint(0, 0));
        }
    }
    else if (pane->state() == DockingPaneBase::Floating) {
        // Dock back to the frame, using the side it came from, and rejoin the tab group that side holds now.
        if (auto* manager = pane->dockingManager()) {
            dockIntoGroup(*manager, pane, dptr()->home_area);
        }
    }

    announceOnScreen();
}

void DockPanel::pin()
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return;
    }

    // Only a pane that owns its splitter can become a strip button: the auto-hide button is created from the splitter
    // the pane leaves, so a tab child (which lives in its group's stack) has none to leave. Asking is honest, doing it
    // silently is not.
    if (state() != DockPanelState::Docked) {
        return;
    }

    // Keep the side for later: dockArea() answers from it while the pane is pinned, and expand() needs it.
    rememberSide();

    // Real auto-hide: pull the pane out of the dock tree and create the strip button (same path as the title-bar pin
    // button).
    if (auto* manager = pane->dockingManager()) {
        manager->hidePane(pane);
    }

    announceOnScreen();
}

void DockPanel::unpin()
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return;
    }

    if (pane->state() == DockingPaneBase::Pinned) {
        if (auto* manager = pane->dockingManager()) {
            manager->unpinPane(pane);
        }
    }

    announceOnScreen();
}

void DockPanel::collapse()
{
    auto* pane = impl<Pane>();
    if (pane == nullptr) {
        return;
    }

    if (pane->state() == DockingPaneBase::Hidden) {
        return;
    }

    if (auto* manager = pane->dockingManager()) {
        // Remember the side while the pane is still in the dock tree, so expand() docks it back there.
        rememberSide();

        // closePane() takes the pane out of the tree: a docked pane is detached from its splitter, a floating one
        // hidden, a pinned one loses its strip button, and a tab child is removed from its group - the last of which
        // asks the close handler on the way. A collapse is a command, not a request, so the handler is off while it
        // runs; that is the rule the old re-entry flag only patched for one of the paths.
        {
            MutedCloseRequest mute(pane);
            manager->closePane(pane);
        }

        // closePane() sets the state but only hides a floating pane; a docked one is reparented away and a pinned one
        // is left inside its flyout, so the widget is hidden explicitly - a collapsed panel is invisible.
        pane->hide();
    }

    announceOnScreen();
}

void DockPanel::expand()
{
    auto* pane = impl<Pane>();
    if (pane == nullptr || pane->state() != DockingPaneBase::Hidden) {
        return;
    }

    auto* manager = pane->dockingManager();
    if (manager == nullptr) {
        return;
    }

    // Dock back to the side it came from, rejoining the tab group that side holds now: the same rule and the same
    // function addPanel() uses, so a window rebuilt panel by panel rebuilds the group it started with instead of
    // a stack of narrow splits. (The library's showPane(Hidden) would float the pane at an arbitrary position.)
    dockIntoGroup(*manager, pane, dptr()->home_area);

    announceOnScreen();
}

void DockPanel::toggleOnScreen()
{
    if (isPinned()) {
        unpin();
    }
    else if (isOnScreen()) {
        collapse();
    }
    else {
        expand();
    }
}

VN_APPFWGUI_NS_END

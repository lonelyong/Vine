#include <vine/appfw/gui/DockPanel.hpp>

#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>

#include <vine/logging/Log.hpp>

#include "ControlData.hpp"
#include "Convert.hpp"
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

namespace
{

/**
 * @brief Takes the close-request handler off a pane for the duration of one framework command.
 *
 * @details
 * - The library asks that handler on two paths: the title button, and a tab group taking one of its members out.
 *   `collapse()` and `setFloating(true)` drive the library through the second one, so without this the panel would run
 *   `onClosing()` - a product's save prompt - for a command that was never a close request.
 * - Muting the hook is the rule, not a flag on one known re-entry: it covers every path the library takes now and
 *   later, and a missing handler reads as "allowed", which is what a command that has already decided needs.
 */
class CloseRequestMuted final
{
  public:
    CloseRequestMuted(DockingPaneContainer* pane, bool (*handler)(DockingPaneContainer*))
      : pane_(pane)
      , handler_(handler)
    {
        pane_->setCloseCallback(nullptr);
    }

    ~CloseRequestMuted() { pane_->setCloseCallback(handler_); }

    CloseRequestMuted(const CloseRequestMuted&)            = delete;
    CloseRequestMuted& operator=(const CloseRequestMuted&) = delete;

  private:
    DockingPaneContainer* pane_;
    bool (*handler_)(DockingPaneContainer*);
};

} // namespace

struct DockPanel::Impl : public ControlData {
    DockFeatures features = DockFeatures::None;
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

bool DockPanel::handleCloseRequest(DockingPaneContainer* container)
{
    auto* panel = static_cast<DockPanel*>(container->userData());
    if (panel == nullptr) {
        return true;
    }

    if (!panel->onClosing()) {
        return false;
    }

    // CLOSING A PANEL HIDES IT. The library's own close would hide the pane as well, but it would take the pane out of
    // every bookkeeping table the window asks (a tab child is removed from its group), and no surface could tell the
    // difference between "closed" and "collapsed". The panel answers first - a subclass may still veto - and then
    // collapses itself, so the pane keeps its identity, its content and its side. The library's close is refused
    // (false) because it has already happened.
    panel->collapse();
    return false;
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
    dptr()->content = c;
    auto* p         = impl<itype>();
    if (!p)
        return;

    // qobject_cast, not static_cast: a UIElement whose impl is not a QWidget must
    // not be reinterpreted as one.
    auto* newWidget = c ? qobject_cast<QWidget*>(c->impl()) : nullptr;

    // The docking library requires a non-null widget in the pane layout;
    // passing nullptr to setClientWidget() would assert/crash. Treat
    // setContent(nullptr) as "keep the current content".
    if (!newWidget)
        return;

    // The pane owns what it shows: the previous client is dropped here, so a caller
    // that handed a UIElement over must not keep owning its impl (see the header).
    auto* oldClient = p->clientWidget();
    p->setClientWidget(newWidget);
    if (oldClient && oldClient != newWidget)
        oldClient->deleteLater();
}

raw_ptr<UIElement> DockPanel::content() const
{
    return dptr()->content;
}

void DockPanel::attach(DockingPaneContainer* container)
{
    if (container == nullptr) {
        return;
    }

    // DockingPanes owns the container lifetime, and the wrapper has to die with it: attachImpl installs the destroyed
    // hook a detached wrapper (constructed with no impl) otherwise never gets (see UIElement).
    attachImpl(container, true);
    dptr()->attached = true;

    // Sync previously-set title and id
    if (!dptr()->title.empty())
        DPC::setContainerName(container, Convert::toQString(dptr()->title));
    if (!dptr()->id.empty())
        DPC::setContainerId(container, Convert::toQString(dptr()->id));

    // The pane and the wrapper now name each other, and the pane's close REQUESTS arrive here. Install both here
    // rather than at the call site: one function says "this wrapper speaks for that pane".
    container->setUserData(this);
    container->setCloseCallback(&DockPanel::handleCloseRequest);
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
            // A tab member can only leave its group through the group's close path, which asks the close handler - so
            // the handler is off while this command runs. Dragging a tab out into a window is not a close request, and
            // a save prompt or a veto here would leave the pane floating AND still listed in its group.
            CloseRequestMuted mute(c, &DockPanel::handleCloseRequest);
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
            CloseRequestMuted mute(c, &DockPanel::handleCloseRequest);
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

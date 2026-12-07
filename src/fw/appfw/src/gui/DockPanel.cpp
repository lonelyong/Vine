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
    DockFeatures features = DockFeatures::None;
    String       title;
    String       id;
    UIElement*   content  = nullptr;
    bool         attached = false; ///< Set by attach(); the id can no longer change after this.
    /// True while collapse() is taking the pane out: the tab group asks the close callback on that path too.
    bool      collapsing = false;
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
    auto* c       = impl<itype>();
    if (c)
        DPC::setContainerName(c, Convert::toQString(t));
}

String DockPanel::title() const
{
    return dptr()->title;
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

void DockPanel::attach(UIObject* container)
{
    if (!container)
        return;

    auto* dpc = static_cast<DockingPaneContainer*>(container);
    // DockingPanes owns the container lifetime, and the wrapper has to die with it: attachImpl installs the
    // destroyed hook a detached wrapper (constructed with no impl) otherwise never gets (see UIElement).
    attachImpl(container, true);
    dptr()->attached = true;

    // Sync previously-set title and id
    if (!dptr()->title.empty())
        DPC::setContainerName(dpc, Convert::toQString(dptr()->title));
    if (!dptr()->id.empty())
        DPC::setContainerId(dpc, Convert::toQString(dptr()->id));

    // Install close callback via lambda — captures 'this' directly, no trampoline needed.
    //
    // CLOSING A PANEL HIDES IT. The library's own close would hide the pane as well, but it would take the pane out of
    // every bookkeeping table the window asks (a tab child is removed from its group), and no surface could tell the
    // difference between "closed" and "collapsed". The panel answers first - a subclass may still veto - and then
    // collapses itself, so the pane keeps its identity, its content and its side. The library's close is refused
    // (false) because it has already happened.
    dpc->setCloseCallback([](DockingPaneContainer* c) -> bool {
        auto* panel = static_cast<DockPanel*>(c->userData());
        if (panel == nullptr) {
            return true;
        }
        // A tab group asks this same callback while collapse() takes its member out. The panel has already decided, so
        // the group must be allowed to drop the tab - refusing here would leave the pane in a group nobody shows.
        if (panel->dptr()->collapsing) {
            return true;
        }
        if (!panel->onClosing()) {
            return false;
        }
        panel->collapse();
        return false;
    });
}

bool DockPanel::isFloating() const
{
    auto* c = impl<itype>();
    return c && c->state() == DockingPaneBase::Floating;
}

bool DockPanel::isPinned() const
{
    auto* c = impl<itype>();
    return c && c->state() == DockingPaneBase::Pinned;
}

bool DockPanel::isCollapsed() const
{
    auto* c = impl<itype>();
    return c && c->state() == DockingPaneBase::Hidden;
}

bool DockPanel::isTabbed() const
{
    auto* c = impl<itype>();
    return c && c->state() == DockingPaneBase::Tabbed;
}

bool DockPanel::isOnScreen() const
{
    auto* c = impl<itype>();
    if (c == nullptr) {
        return false;
    }

    switch (c->state()) {
    case DockingPaneBase::Docked:
    case DockingPaneBase::Tabbed:
    case DockingPaneBase::Floating: return true;
    default: return false;
    }
}

void DockPanel::announceVisibility()
{
    visibilityChanged.trigger(*this, dptr()->visibility_args);
}

DockAreas DockPanel::dockArea() const
{
    auto* c = impl<itype>();
    if (!c)
        return DockAreas::None;
    auto state = c->state();
    switch (state) {
    case DockingPaneBase::Docked:
    case DockingPaneBase::Tabbed:
    {
        // Derive the current area dynamically so it stays correct even after
        // the pane was moved by dragging (the stored _vn_dockarea property
        // is only refreshed by addDockPanel()).
        auto* mgr = c->dockingManager();
        if (mgr) {
            switch (mgr->dockPositionOf(c)) {
            case DockingPaneManager::dockLeft: return DockAreas::Left;
            case DockingPaneManager::dockRight: return DockAreas::Right;
            case DockingPaneManager::dockTop: return DockAreas::Top;
            case DockingPaneManager::dockBottom: return DockAreas::Bottom;
            default: break;
            }
        }
        // Fall back to the remembered area if the position cannot be derived.
        return rememberedDockArea(c);
    }
    case DockingPaneBase::Floating: return DockAreas::None;
    // A collapsed or auto-hidden pane occupies no side, but it still HAS one: restore() docks it back there, so the
    // answer names where it will return instead of None (which would only say "not on screen", a fact isOnScreen()
    // already carries).
    default: return rememberedDockArea(c);
    }
}

void DockPanel::setFloating(bool floating)
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (floating) {
        if (c->state() != DockingPaneBase::Floating) {
            // Remember where the pane sits now: a user may have dragged it to
            // another side, and docking back must return it to that side.
            rememberDockArea(c);

            // Really float: detach from the dock tree (which frees the space
            // for the remaining panes) and keep the current position.
            // floatPane(QPoint) records the global position before detaching
            // and restores it afterwards; a manual closePane() would leave the
            // pane at its old parent-relative coordinates.
            c->floatPane(QPoint(0, 0));
        }
    }
    else if (c->state() == DockingPaneBase::Floating) {
        auto* mgr = c->dockingManager();
        if (!mgr)
            return;

        // Dock back to the frame, using the remembered dock area, and rejoin the tab group that side holds now.
        const DockAreas area = rememberedDockArea(c);
        DockingPaneBase* neighbour = dockNeighbourFor(*mgr, area, c);
        mgr->dockPane(c, neighbour != nullptr ? DockingPaneManager::dockTab
                                              : dockPositionFor(area, DockingPaneManager::dockRight),
                      neighbour);
    }

    announceVisibility();
}

void DockPanel::pin()
{
    auto* c = impl<itype>();
    if (!c)
        return;

    if (c->state() != DockingPaneBase::Pinned) {
        // Keep the area for later (dockArea() answers from it while the pane is
        // pinned, because a pinned pane is no longer in the dock tree).
        rememberDockArea(c);

        // Real auto-hide: pull the pane out of the dock tree and create the
        // strip button (same path as the title-bar pin button).
        if (auto* mgr = c->dockingManager())
            mgr->hidePane(c);
    }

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

    if (auto* mgr = c->dockingManager()) {
        // Remember the side while the pane is still in the dock tree, so restore() docks it back there.
        // closePane() then takes it out: a docked pane is detached, a floating one hidden, a pinned one loses its
        // strip button, and a tab child is removed from its group (which asks the close callback on the way - the flag
        // is what lets that one through without collapsing twice).
        rememberDockArea(c);
        dptr()->collapsing = true;
        mgr->closePane(c);
        dptr()->collapsing = false;
        // closePane() only hides a floating pane; make sure a collapsed pane is invisible until restore().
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

    auto* mgr = c->dockingManager();
    if (!mgr)
        return;

    // Dock back to the remembered side instead of floating the pane at an arbitrary position (the library's
    // showPane(Hidden) would do exactly that), and rejoin the tab group that side holds now - the same one rule
    // addDockPanel() uses, so a window restored panel by panel rebuilds the group it started with instead of a stack of
    // narrow splits.
    const DockAreas area = rememberedDockArea(c);
    DockingPaneBase* neighbour = dockNeighbourFor(*mgr, area, c);
    mgr->dockPane(c, neighbour != nullptr ? DockingPaneManager::dockTab
                                          : dockPositionFor(area, DockingPaneManager::dockLeft),
                  neighbour);

    // A tab child lives in its group's stack: showing its container would pop the container out as a top-level window.
    if (c->state() != DockingPaneBase::Tabbed) {
        c->show();
    }

    announceVisibility();
}

VN_APPFWGUI_NS_END

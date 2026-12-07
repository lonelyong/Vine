#include <vine/appfw/gui/DockPanelManager.hpp>

#include <algorithm>

#include <DockingPaneBase.h>
#include <DockingPaneContainer.h>
#include <DockingPaneManager.h>
#include <QDockWidget>
#include <QMainWindow>
#include <QSize>
#include <QUuid>

#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/UIElement.hpp>
#include <vine/logging/Log.hpp>

#include "Convert.hpp"
#include "DockPanelRequest.hpp"
#include "DockPlacement.hpp"


VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Minimal UIElement wrapper around the docking manager's root QWidget.
 */
class DockRootWidget final : public UIElement {
  public:
    explicit DockRootWidget(UIObject* impl)
      : UIElement(impl)
    {}
};

/**
 * @brief Answers the wrapper a pane speaks for.
 *
 * @param pane Pane to look up.
 * @return The wrapper, or nullptr for an internal container (a tab group) or a pane without one.
 */
DockPanel* wrapperOf(DockingPaneBase* pane)
{
    auto* container = qobject_cast<DockingPaneContainer*>(pane);
    if (container == nullptr) {
        return nullptr;
    }
    return static_cast<DockPanel*>(container->userData());
}

} // namespace

struct DockPanelManager::Impl {
    std::unique_ptr<DockingPaneManager> dockingMgr;
    std::unique_ptr<UIElement>          rootElement;

    /// What was last installed through setCentralWidget(); borrowed, never deleted here.
    UIElement* central = nullptr;
};

DockPanelManager::DockPanelManager()
  : d(new Impl)
{
    d->dockingMgr = std::make_unique<DockingPaneManager>();
}

DockPanelManager::~DockPanelManager() = default;

void DockPanelManager::setWindow(UIElement* wnd)
{
    // qobject_cast, not static_cast: a UIElement whose impl is not a QWidget must not be reinterpreted as one.
    auto* widget = wnd != nullptr ? qobject_cast<QWidget*>(wnd->impl()) : nullptr;
    if (widget == nullptr) {
        VN_LOGW("DockPanelManager::setWindow(): the element has no QWidget implementation; the window is not set");
        return;
    }

    d->dockingMgr->setMainWindow(widget);
}

void DockPanelManager::setCentralWidget(UIElement* widget)
{
    if (widget == nullptr)
        return;

    if (auto* impl = qobject_cast<QWidget*>(widget->impl())) {
        d->dockingMgr->setClientWidget(impl);
        d->central = widget;
    }
    else {
        VN_LOGW("DockPanelManager::setCentralWidget(): the element has no QWidget implementation; ignored");
    }
}

raw_ptr<UIElement> DockPanelManager::centralWidget() const
{
    return d->central;
}

raw_ptr<UIElement> DockPanelManager::root() const
{
    if (!d->rootElement) {
        d->rootElement = std::make_unique<DockRootWidget>(d->dockingMgr->widget());
        // DockingPanes/QMainWindow owns the central widget, not the wrapper.
        d->rootElement->setOwnsImpl(false);
    }
    return d->rootElement.get();
}

DockPanel* DockPanelManager::createDockPanel(const String& id, const String& title, UIElement* content, DockAreas area)
{
    auto* panel = new DockPanel();
    if (!id.empty())
        panel->setId(id);
    if (!title.empty())
        panel->setTitle(title);
    if (content != nullptr)
        panel->setContent(content);

    if (!addDockPanel(panel, area)) {
        delete panel; // refused, so ownership never moved
        return nullptr;
    }
    return panel;
}

DockPanel* DockPanelManager::createDockPanel(const String& title, UIElement* content, DockAreas area)
{
    return createDockPanel(String(), title, content, area);
}

DockPanel* DockPanelManager::createDockPanel(const String& title, DockAreas area)
{
    return createDockPanel(String(), title, nullptr, area);
}

bool DockPanelManager::addDockPanel(DockPanel* panel, DockAreas area)
{
    if (panel == nullptr)
        return false;

    // The library owns "is there a window": asking it is the one answer. A cached flag could keep saying yes after the
    // window went away, or disagree with a manager that never had one.
    if (d->dockingMgr->mainWindow() == nullptr) {
        VN_LOGW("DockPanelManager::addDockPanel(): setWindow() has not been called; the panel is not registered");
        return false;
    }

    if (!isSingleDockSide(area)) {
        VN_LOGW("DockPanelManager::addDockPanel(): the area must be exactly one side; the panel is not registered");
        return false;
    }

    if (!panel->id().empty() && findById(panel->id()) != nullptr) {
        VN_LOGW("DockPanelManager::addDockPanel(): the id is already registered; the panel is not registered");
        return false;
    }

    auto* manager = d->dockingMgr.get();

    auto* dp = panel->impl<DockingPaneContainer>();

    if (!dp) {
        // WHERE THE PANEL GOES IS DECIDED BEFORE THE PANE EXISTS. A pane created floating and docked afterwards keeps its
        // top-level window for good: the docking library's tab group only adopts the CLIENT widget, so the container - the
        // floating window - is never taken into the layout, and a window full of docked panels starts as a stack of small
        // tool windows over it. One decision, made once: a side, and the pane that side's group already holds.
        DockingPaneBase* neighbour = dockNeighbourFor(*manager, area, nullptr);
        const DockingPaneManager::DockPosition pos =
          neighbour != nullptr ? DockingPaneManager::dockTab : dockPositionFor(area, DockingPaneManager::dockRight);

        // The id is claimed here. An empty one is generated, and random, so it cannot collide with another panel's.
        if (panel->id().empty()) {
            panel->setId(Convert::fromQString(QUuid::createUuid().toString()));
        }

        // WHAT THE PANE SHOWS IS DECIDED HERE TOO: a content element with a QWidget implementation is handed over as the
        // pane's client directly, so a panel that starts with content costs no placeholder that is created and dropped
        // again. Only a panel with none needs the widget the library requires, and that placeholder stays the client
        // until setContent() replaces it.
        QWidget* client = nullptr;
        if (auto* content = panel->content()) {
            client = qobject_cast<QWidget*>(content->impl());
            if (client == nullptr) {
                VN_LOGW("DockPanelManager::addDockPanel(): the content has no QWidget implementation; the panel starts empty");
            }
        }
        if (client == nullptr) {
            client = new QWidget();
        }

        auto* created = manager->createPane(Convert::toQString(panel->id()), Convert::toQString(panel->title()), client,
                                            QSize(200, 200), pos, neighbour);
        dp            = qobject_cast<DockingPaneContainer*>(created);
        if (!dp) {
            return false;
        }
        panel->attach(dp);
    }
    else {
        // A pane that already exists is placed by the same rule as a returning one.
        dockIntoGroup(*manager, dp, area);
    }

    // A pane that was never shown stays hidden when its splitter is already laid out, and createPane() only shows a
    // floating one. A tab child is the exception: it lives in its group's stack, and showing its container would pop
    // the container out as a top-level window.
    if (dp->state() != DockingPaneBase::Tabbed) {
        static_cast<QWidget*>(dp)->show();
    }

    // Remember which side this panel belongs to, so a collapsed one docks back there instead of falling back to a guess.
    panel->rememberSide();

    return true;
}

void DockPanelManager::removeDockPanel(DockPanel* panel)
{
    if (!panel)
        return;

    auto* dpc = panel->impl<DockingPaneContainer>();
    if (dpc == nullptr) {
        delete panel; // never registered: a wrapper with no pane
        return;
    }

    // THE ONE QUESTION, ASKED ONCE. `onClosing()` answers "may this panel leave the user's view?", and the library's
    // close only asks it on the tab path - so a docked panel used to be destroyed without being asked, which is the
    // opposite of what this function promises. The manager asks here, for every state, and then closes with the handler
    // removed so nothing below turns the removal into a collapse.
    if (!panel->onClosing()) {
        return; // vetoed: the panel and its pane stay exactly as they were
    }

    {
        // The pane dies, not hides: the request hook is off while it closes. The guard puts it back on the way out, so
        // a pane the library does not hide (a command that failed) keeps answering its own close button.
        DockPanel::MutedCloseRequest mute(dpc);
        d->dockingMgr->closePane(dpc);
    }

    // A close that did not hide the pane cannot be completed: keep the panel whole rather than disposing of a pane the
    // window still shows.
    if (dpc->state() != DockingPaneBase::Hidden) {
        VN_LOGW("DockPanelManager::removeDockPanel(): the pane was not hidden by the close; the panel is kept");
        return;
    }

    // The hook dereferences userData() as a DockPanel and the wrapper is about to die: it goes for good here.
    dpc->setCloseCallback(nullptr);

    // The pane is hidden and no tab group references it, so the library may dispose of it: deletePane() schedules that.
    // Ownership has to move with it - the wrapper must stop deleting the same container, otherwise
    // UIElement::~UIElement() and the queued delete both free it.
    dpc->setUserData(nullptr);
    panel->setOwnsImpl(false);
    d->dockingMgr->deletePane(dpc);

    delete panel;
}

DockPanel* DockPanelManager::findById(const String& id) const
{
    for (DockPanel* panel : panels()) {
        if (panel->id() == id) {
            return panel;
        }
    }
    return nullptr;
}

DockPanel* DockPanelManager::findByTitle(const String& title) const
{
    for (DockPanel* panel : panels()) {
        if (panel->title() == title) {
            return panel;
        }
    }
    return nullptr;
}

int DockPanelManager::count() const
{
    // Only panes that correspond to a real DockPanel wrapper are counted; internal tabbed containers (and any pane
    // without userData) are excluded.
    int n = 0;
    for (int i = 0; i < d->dockingMgr->paneCount(); ++i) {
        if (wrapperOf(d->dockingMgr->pane(i)) != nullptr) {
            ++n;
        }
    }
    return n;
}

std::vector<DockPanel*> DockPanelManager::panels() const
{
    std::vector<DockPanel*> result;
    for (int i = 0; i < d->dockingMgr->paneCount(); ++i) {
        if (auto* wrapper = wrapperOf(d->dockingMgr->pane(i))) {
            result.push_back(wrapper);
        }
    }
    return result;
}

VN_APPFWGUI_NS_END

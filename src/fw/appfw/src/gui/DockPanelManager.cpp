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
 * @brief Counts the sides named by a DockAreas value.
 *
 * @param area Area flags.
 * @return 0 for `None`, 1 for exactly one side, more than 1 for a multi-side value.
 */
int dockSideCount(DockAreas area)
{
    int count = 0;
    if (testFlag(area, DockAreas::Left))
        ++count;
    if (testFlag(area, DockAreas::Top))
        ++count;
    if (testFlag(area, DockAreas::Right))
        ++count;
    if (testFlag(area, DockAreas::Bottom))
        ++count;
    return count;
}

} // namespace

struct DockPanelManager::Impl {
    std::unique_ptr<DockingPaneManager> dockingMgr;
    std::unique_ptr<UIElement>          rootElement;

    /// What was last installed through setCentralWidget(); borrowed, never deleted here.
    UIElement* central = nullptr;

    /// Whether setWindow() accepted a QWidget; add/remove refuse without it.
    bool window_set = false;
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
    d->window_set = true;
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

    if (!d->window_set) {
        VN_LOGW("DockPanelManager::addDockPanel(): setWindow() has not been called; the panel is not registered");
        return false;
    }

    if (dockSideCount(area) != 1) {
        VN_LOGW("DockPanelManager::addDockPanel(): the area must be exactly one side; the panel is not registered");
        return false;
    }

    if (!panel->id().empty() && findById(panel->id()) != nullptr) {
        VN_LOGW("DockPanelManager::addDockPanel(): the id is already registered; the panel is not registered");
        return false;
    }

    auto* mgr = d->dockingMgr.get();

    auto* dp = panel->impl<DockingPaneContainer>();
    if (!dp) {
        // Keep the caller-set id; only generate a random one when unset to
        // guarantee uniqueness.
        QString panelId;
        if (panel->id().empty()) {
            panelId = QUuid::createUuid().toString();
            auto q8 = panelId.toUtf8();
            panel->setId(String(reinterpret_cast<const String::value_type*>(q8.constData()), q8.size()));
        }
        else {
            panelId = QString::fromUtf8(panel->id().data(), static_cast<int>(panel->id().size()));
        }
        auto    title        = panel->title();
        QString qtitle       = QString::fromUtf8(title.data(), static_cast<int>(title.size()));
        // Qt Debug asserts on addWidget(nullptr), so pass a temporary placeholder
        QWidget* placeholder = new QWidget();
        auto*    newPane     = mgr->createPane(panelId, qtitle, placeholder, QSize(200, 200), DockingPaneManager::dockFloat, nullptr);
        panel->attach(reinterpret_cast<UIObject*>(newPane));
        // Tag for later lookup via DockPanelManager::panels()
        auto* dpc = qobject_cast<DockingPaneContainer*>(newPane);
        if (dpc) {
            dpc->setUserData(static_cast<void*>(panel));
            // Replace placeholder with actual content if set
            if (auto* content = panel->content()) {
                auto* w = static_cast<QWidget*>(content->impl());
                if (w) {
                    w->setParent(nullptr);
                    dpc->setClientWidget(w);
                    // The temporary placeholder widget was removed from the
                    // pane layout by setClientWidget(); drop it so we do not
                    // leak one QWidget per dock panel.
                    placeholder->deleteLater();
                }
            }
        }
        dp = dpc;
    }
    if (!dp)
        return false;

    DockingPaneManager::DockPosition pos;
    DockingPaneBase*                 neighbor = nullptr;

    // Convert DockAreas → DockingPaneManager::DockPosition
    if (testFlag(area, DockAreas::Right))
        pos = DockingPaneManager::dockRight;
    else if (testFlag(area, DockAreas::Top))
        pos = DockingPaneManager::dockTop;
    else if (testFlag(area, DockAreas::Bottom))
        pos = DockingPaneManager::dockBottom;
    else
        pos = DockingPaneManager::dockLeft;

    // Find a tab neighbour in the same area, so a second panel joins the first instead of splitting the side.
    for (int i = 0; i < mgr->paneCount(); ++i) {
        auto* other = mgr->pane(i);
        if (other == dp)
            continue;
        auto* oc = qobject_cast<DockingPaneContainer*>(other);
        if (!oc)
            continue;
        auto st = oc->state();
        if (st == DockingPaneBase::Docked || st == DockingPaneBase::Tabbed) {
            // Check if this panel is in the same target area via stored property
            auto areaVar = oc->property("_vn_dockarea");
            if (areaVar.isValid() && areaVar.toInt() == static_cast<int>(area)) {
                neighbor = other; // first match = tab neighbour
                break;
            }
        }
    }

    if (neighbor)
        pos = DockingPaneManager::dockTab;

    mgr->dockPane(dp, pos, neighbor);

    // Remember which area this panel belongs to
    if (auto* dpc = qobject_cast<DockingPaneContainer*>(dp))
        dpc->setProperty("_vn_dockarea", static_cast<int>(area));

    return true;
}

void DockPanelManager::removeDockPanel(DockPanel* panel)
{
    if (!panel)
        return;

    auto* dpc = panel->impl<DockingPaneContainer>();
    if (dpc) {
        d->dockingMgr->closePane(dpc);

        // If the close actually went through, the pane is now hidden and
        // no longer referenced by any tabbed container, so the library may
        // dispose of it: deletePane() schedules that. Ownership has to move with
        // it - the wrapper must stop deleting the same container, otherwise
        // UIElement::~UIElement() and the queued delete both free it.
        //
        // If the close was vetoed (onClosing() returned false), the pane is
        // still alive and visible: keep the wrapper (and the pane) untouched so
        // nothing dangles.
        if (dpc->state() != DockingPaneBase::Hidden)
            return;

        // The pane's close callback dereferences userData() as a DockPanel, and
        // closing a tab or a flyout runs it again: it must not outlive the
        // wrapper.
        dpc->setUserData(nullptr);
        panel->setOwnsImpl(false);

        d->dockingMgr->deletePane(dpc);
    }
    delete panel;
}

DockPanel* DockPanelManager::findById(const String& id) const
{
    for (int i = 0; i < d->dockingMgr->paneCount(); ++i) {
        auto* pane = d->dockingMgr->pane(i);
        auto* dpc  = qobject_cast<DockingPaneContainer*>(pane);
        if (!dpc)
            continue;
        auto* wrapper = static_cast<DockPanel*>(dpc->userData());
        if (wrapper && wrapper->id() == id)
            return wrapper;
    }
    return nullptr;
}

DockPanel* DockPanelManager::findByTitle(const String& title) const
{
    for (int i = 0; i < d->dockingMgr->paneCount(); ++i) {
        auto* pane = d->dockingMgr->pane(i);
        auto* dpc  = qobject_cast<DockingPaneContainer*>(pane);
        if (!dpc)
            continue;
        auto* wrapper = static_cast<DockPanel*>(dpc->userData());
        if (wrapper && wrapper->title() == title)
            return wrapper;
    }
    return nullptr;
}

int DockPanelManager::count() const
{
    // Only panes that correspond to a real DockPanel wrapper are counted;
    // internal tabbed containers (and any pane without userData) are excluded.
    return static_cast<int>(panels().size());
}

std::vector<DockPanel*> DockPanelManager::panels() const
{
    std::vector<DockPanel*> result;
    for (int i = 0; i < d->dockingMgr->paneCount(); ++i) {
        auto* pane = d->dockingMgr->pane(i);
        auto* dpc  = qobject_cast<DockingPaneContainer*>(pane);
        if (!dpc)
            continue;
        auto* wrapper = static_cast<DockPanel*>(dpc->userData());
        if (wrapper)
            result.push_back(wrapper);
    }
    return result;
}

VN_APPFWGUI_NS_END

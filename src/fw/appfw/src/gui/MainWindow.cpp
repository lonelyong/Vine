#include <vine/appfw/gui/MainWindow.hpp>

#include <algorithm>
#include <memory>

#include <QApplication>
#include <QDockWidget>
#include <QGuiApplication>
#include <QIcon>
#include <QPalette>
#include <QScreen>
#include <QSize>
#include <QTimer>
#include <QWindow>
#include <SARibbon.h>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/Gui.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/StatusBar.hpp>

#include "ApplicationMark.hpp"
#include "MainWindowImpl.hpp"
#include "TextConversion.hpp"
#include "WindowData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(MainWindow, Window)

struct MainWindow::Impl : public WindowData {
    std::unique_ptr<RibbonBar>        ribbon_bar;
    std::unique_ptr<StatusBar>        status_bar;
    std::unique_ptr<DockPanelManager> dock_panel_mgr;
    std::unique_ptr<Backstage>        backstage;

    /// The host's application name; the title falls back to it when no document is presented.
    String application_title;

    /// The title of the document currently presented; empty means no document.
    String document_title;

    /// The document host that installed itself into this window's central area; borrowed, null until it does.
    CentralDocumentHost* central_host = nullptr;

    /**
     * @brief Applies the composed title to the native window: the document title beside the application name, or the
     *        application name alone when no document is presented.
     *
     * @param window The window whose native title is updated.
     */
    void applyTitle(MainWindow& window) const
    {
        String title = document_title;
        if (title.empty()) {
            title = application_title;
        }
        else if (!application_title.empty()) {
            title += u8" — ";
            title += application_title;
        }
        window.setWindowTitle(title);
    }

    ~Impl();
};

MainWindow::Impl::~Impl()
{
    // The ribbon borrows the Backstage; clear the subscription before the owned object dies.
    if (ribbon_bar) {
        ribbon_bar->setBackstage(nullptr);
    }
}

namespace
{

using itype = MainWindowImpl;

/// Side of the application mark drawn in the ribbon title bar, in logical pixels: 16 px (32 px on a 2x display) inside
/// SARibbon's 1 px padding on each side (18 px widget). The mark SVGs fill nearly all of their canvas, so this keeps the
/// visible glyph at text scale instead of SARibbon's full-height default.
constexpr int kTitleMarkSize = 16;

MainWindow* s_current_main_window = nullptr;

} // namespace

MainWindowImpl::MainWindowImpl(QWidget* parent)
  : SARibbonMainWindow(parent)
{
    setScreen(qApp->primaryScreen());

    // Subscribe to the app theme: GuiApplication is the sole theme authority;
    // here we only map and apply it.
    if (auto* app = obj_cast<GuiApplication>(Application::current())) {
        theme_handler_ = app->theme_changed.connect([this](Theme) { QTimer::singleShot(0, this, [this] { applyAppTheme(); }); });
    }

    QTimer::singleShot(0, this, [this] { applyAppTheme(); });
    applyAppTheme();
}

MainWindowImpl::~MainWindowImpl() = default;

void MainWindowImpl::applyAppTheme()
{
    const auto* app = obj_cast<GuiApplication>(Application::current());
    if (app == nullptr) {
        return;
    }
    setRibbonTheme(app->theme() == Theme::Dark ? SARibbonTheme::RibbonThemeDark : SARibbonTheme::RibbonThemeOffice2021Blue);

    // The ribbon title bar draws the application mark itself (the window is frameless); give it 16 px inside SARibbon's
    // 1 px padding instead of its full-height default, and let the in-window mark follow the dark/light colourway.
    // The shared resolver picks the readable variant: an unreadable `logo_dark` falls back to the primary mark (and
    // then the framework's default mark) instead of leaving the title bar without an icon.
    SARibbonBar* const             bar        = ribbonBar();
    SARibbonTitleIconWidget* const title_icon = bar != nullptr ? bar->titleIconWidget() : nullptr;
    if (title_icon == nullptr) {
        return;
    }
    const QIcon mark = detail::themedMark(app->appInfo(), app->theme());
    if (!mark.isNull()) {
        title_icon->setIcon(mark);
    }
    title_icon->setIconSize(QSize(kTitleMarkSize, kTitleMarkSize));
}

MainWindow::MainWindow()
  : Window(new Impl(), new MainWindowImpl(nullptr))
{
    s_current_main_window = this;

    dptr()->ribbon_bar     = std::make_unique<RibbonBar>(this);
    dptr()->status_bar     = std::make_unique<StatusBar>(this);
    dptr()->dock_panel_mgr = std::make_unique<DockPanelManager>();
    dptr()->dock_panel_mgr->setWindow(this);

    // The base title is the application's, not the framework's: it is the name the host declared in AppConfig, which
    // Application::appInfo() carries, so the title bar and the about content cannot disagree. A window built without
    // an application keeps the framework name. The document host adds the current document's title on top of it.
    if (const auto* application = Application::current(); application != nullptr && !application->appInfo().name.empty()) {
        dptr()->application_title = application->appInfo().name;
    }
    else {
        dptr()->application_title = u8"Vine";
    }
    dptr()->applyTitle(*this);
    impl<itype>()->setMinimumSize(QSize(800, 600));
    // The opening size is STATED, not inherited from the dock layout. Without an explicit size Qt sizes
    // the first show from the layout's size hint, which follows the dock contents: a start whose console
    // log is long opened the window several times larger (measured up to 3418x1110, and six starts gave
    // six different render areas). 800x600 is the documented default the picture is judged at - without an explicit
    // size the app's own start-up size is NOT deterministic; a resize the user makes afterwards is left alone.
    impl<itype>()->resize(QSize(800, 600));
    // qobject_cast, not static_cast: the wrapper is built around a QWidget here, but unwrapping a UIElement is the one
    // place the checked cast is required (see the same rule in DockPanelManager.cpp and DockPanel.cpp).
    impl<itype>()->setCentralWidget(qobject_cast<QWidget*>(dptr()->dock_panel_mgr->root()->impl()));
    impl<itype>()->setStatusBar(dptr()->status_bar->impl<QStatusBar>());
    // The window is frameless (SARibbon's ribbon frame), so on a background of the same colour it has no
    // visible boundary and no system shadow. These two switch that back on: a 1px border in the Windows theme
    // (accent) colour, and the DWM drop shadow. Both keep the client area covering the whole window -- the
    // system buttons stay flush in the corner and nothing of the window frame shows at the edges.
    impl<itype>()->setFrameBorderEnabled(true);
    impl<itype>()->setFrameShadowEnabled(true);

    // QMainWindow::setStatusBar takes ownership of the status bar widget, so the
    // wrapper must not delete it (owns_impl=false avoids a double-free with Qt's
    // parent-child cleanup when the window is destroyed first).
    dptr()->status_bar->setOwnsImpl(false);

    auto ribbon = impl<itype>()->ribbonBar();
    ribbon->setContentsMargins(5, 0, 5, 0);

    // The application button is the way into the Backstage / application menu, so its label is UI text like the rest
    // of this layer. It goes through RibbonBar's setter instead of writing into the SARibbon button directly: a host
    // that speaks another language then has one documented place to change, and the default stays in one place.
    dptr()->ribbon_bar->setApplicationText(vn::appfw::translate("appfw", "File"));
}

MainWindow::~MainWindow()
{
    if (s_current_main_window == this) {
        s_current_main_window = nullptr;
    }
    // d (and its owned ribbon/status/dock members) is deleted by UIElement.
}

MainWindow* MainWindow::current()
{
    return s_current_main_window;
}

rptr<RibbonBar> MainWindow::ribbonBar() const
{
    return dptr()->ribbon_bar.get();
}

rptr<StatusBar> MainWindow::statusBar() const
{
    return dptr()->status_bar.get();
}

rptr<DockPanelManager> MainWindow::dockPanelManager() const
{
    return dptr()->dock_panel_mgr.get();
}

void MainWindow::setDocumentTitle(const String& title)
{
    if (dptr()->document_title == title) {
        return;
    }
    dptr()->document_title = title;
    dptr()->applyTitle(*this);
}

String MainWindow::documentTitle() const
{
    return dptr()->document_title;
}

rptr<CentralDocumentHost> MainWindow::centralDocumentHost() const
{
    return dptr()->central_host;
}

void MainWindow::adoptDocumentHost(CentralDocumentHost* host)
{
    dptr()->central_host = host;
}

void MainWindow::setBackstage(Backstage* backstage)
{
    if (dptr()->backstage.get() == backstage) {
        return;
    }

    if (dptr()->ribbon_bar) {
        dptr()->ribbon_bar->setBackstage(nullptr);
    }

    dptr()->backstage.reset(backstage);

    if (dptr()->ribbon_bar && backstage != nullptr) {
        dptr()->ribbon_bar->setBackstage(backstage);
    }
}

Backstage* MainWindow::backstage() const
{
    return dptr()->backstage.get();
}

inline auto MainWindow::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto MainWindow::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

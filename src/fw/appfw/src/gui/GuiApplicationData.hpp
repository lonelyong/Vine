#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <vine/Signal.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

#include "../ApplicationData.hpp"

VN_APPFWGUI_NS_BEGIN

class BootSplash;
class MainWindow;
class DocumentViewRegistry;
class CommandInputFormRegistry;
class CentralDocumentHost;
class ProgressPresenter;
class WindowBackgroundRule;

struct GuiApplicationData : public ApplicationData {
    /**
     * @brief Defined in GuiApplication.cpp: it builds the framework's host tables and destroys the widgets below,
     *        whose types this header only forward-declares.
     */
    GuiApplicationData();
    /**
     * @brief Defined in GuiApplication.cpp: it destroys the widgets below, whose types this header only forward-declares.
     */
    ~GuiApplicationData() override;

    /// The main window: created by the constructor, shown by startupEnd(). Declared FIRST so it is destroyed LAST of
    /// the widgets below - the document host hands the central slot back through this window's dock manager.
    std::unique_ptr<MainWindow> main_window;

    /// The status bar's progress presenter; BORROWED (the native widget belongs to the status bar, and the wrapper
    /// destroys itself with that widget), exposed through GuiApplication::progressPresenter().
    ProgressPresenter* progress_presenter = nullptr;

    /// Which view presents which document type. GUI-only: a view is a UIElement, so a headless run has no views at all.
    std::unique_ptr<DocumentViewRegistry> view_registry;

    /// Which command's input a product presents with its own form. Built with the application data (before the user IO,
    /// which binds it), so a form can be registered from a plugin's load() and consulted by the collector.
    std::unique_ptr<CommandInputFormRegistry> input_form_registry;

    /// Shows the current document in the central client area (see CentralDocumentHost). Created with the registry.
    std::unique_ptr<CentralDocumentHost> central_host;

    /// The startup frame, or nullptr when none is shown (disabled, or the boot has ended). Declared LAST so it dies
    /// first: it is the one window the boot puts up, and what it covered has to be gone before it is taken down.
    std::unique_ptr<BootSplash> boot_splash;

    /// Whether the boot has ended (startupEnd() ran). A frame that is still up after that is one the host never
    /// called for - not a host that forgot the call, which is what the warnings key on.
    bool boot_ended = false;

    /// Theme currently applied to the GUI.
    Theme theme = Theme::Light;

    /// Whether theme changes follow the system setting rather than the stored choice.
    bool follow_system = true;

    /// The application's window background rule: keeps every top-level window's native surface in its palette's
    /// `QPalette::Window` colour from first exposure, before Qt's first paint (see WindowBackgroundRule.hpp). Declared
    /// last so it is destroyed first, before the widgets whose windows it covers.
    std::unique_ptr<WindowBackgroundRule> window_background_rule;
};

VN_APPFWGUI_NS_END

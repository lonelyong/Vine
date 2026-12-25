#pragma once

#include <cstdint>
#include <memory>

#include <vine/appfw/Application.hpp>

#include <vine/Signal.hpp>
#include <vine/Ptr.hpp>

VN_APPFWGUI_NS_BEGIN

class MainWindow;
class BootSplash;
class Window;
class DocumentViewRegistry;
class CommandInputFormRegistry;
class CentralDocumentHost;
class ProgressPresenter;

/**
 * @brief Application theme.
 */
enum class Theme : std::uint8_t
{
    Light, // Light theme.
    Dark   // Dark theme.
};

class VN_APPFW_API GuiApplication : public Application {
    VN_OBJECT_META_DECL
  public:
    /**
     * @brief Builds the GUI application from its configuration.
     *
     * Same initialization as Application - identity, managers, the configuration file - with a QApplication instead of
     * a QCoreApplication, and then the windows: the startup frame when AppConfig::splash enables it, and the main
     * window. Creation and presentation are two steps: the constructor builds what the application is made of and puts
     * nothing on screen, run() shows it (see startupStart()) once the boot has built everything. A host that never
     * runs the loop presents its window the same way a leaf does - by ending the startup phase from its own class (see
     * startupEnd()).
     *
     * @param config Application configuration.
     * @param argc Command line argument count.
     * @param argv Command line arguments.
     */
    GuiApplication(const AppConfig& config, int argc, char** argv);

    /**
     * @brief Builds the GUI application with a default configuration (a test, a tool): no startup frame.
     *
     * @param argc Command line argument count.
     * @param argv Command line arguments.
     */
    GuiApplication(int argc, char** argv);

    ~GuiApplication() override;

  public:
    /**
     * @brief Set and apply the theme immediately.
     *
     * @details
     * - The applied palette is the application's one theme palette. On Windows, its `QPalette::Window` colour is also
     *   every top-level QWidget window's native surface background from the moment the window is exposed, before Qt's
     *   first paint (`appfw-window-background.md`); a window shown or erased after this call uses the new colour, and
     *   Qt's first paint covers the same pixels. Translucent (`Qt::WA_TranslucentBackground`), `Qt::WA_NoSystemBackground`
     *   and QWindow-only surfaces keep what they paint.
     * - In follow-system mode the next system theme change takes precedence.
     *
     * @param theme Theme to apply.
     */
    void setTheme(Theme theme);

    /**
     * @brief Get the currently effective theme.
     *
     * @return The theme applied to the application. On Windows, its palette's `QPalette::Window` colour is the native
     *         surface background every top-level QWidget window shows from its first exposure, before Qt's first
     *         paint.
     */
    Theme theme() const;

    /**
     * @brief Enable or disable following the system theme.
     * @param follow True to follow the system theme.
     */
    void setFollowSystemTheme(bool follow);

    /**
     * @brief Whether the system theme is being followed.
     */
    bool followSystemTheme() const;

    /**
     * @brief Get the main window created during construction.
     *
     * The main window is created when the application is constructed and
     * remains valid for the whole application lifetime.
     */
    rptr<MainWindow> mainWindow() const;

    /**
     * @brief Returns the view registry: which view presents which document type.
     *
     * GUI-ONLY, and that is the point: a view is a UIElement, so the headless Application has no registry at all rather
     * than one nobody could fill. Plugins register their views here (a plugin may register the view of a document type
     * it does not own), and the central host looks documents up in it.
     *
     * @return The registry, owned by this application; never null for a constructed GuiApplication.
     */
    rptr<DocumentViewRegistry> viewRegistry() const;

    /**
     * @brief Returns the input-form table: which command's input a product presents with its own form.
     *
     * @details
     * - GUI-ONLY, like the view registry: a form is a UIElement, so a headless Application has none rather than an empty
     *   table nobody could fill. A product registers a form for a command whose input depends on the dispatch target
     *   (the open document); the visual collector prefers it over the generated form and falls back when none is
     *   registered.
     * - It exists before the user IO (`createUserIO()` binds it), so registration from a plugin's `load()` and the
     *   collector's lookup share one table.
     *
     * @return The registry, owned by this application; never null for a constructed GuiApplication.
     */
    rptr<CommandInputFormRegistry> commandInputFormRegistry() const;

    /**
     * @brief Returns the document host this application built for its main window.
     *
     * @details
     * - The framework's default document GUI, not an application's: it follows current_changed/closed and keeps one
     *   view per document instance (see CentralDocumentHost for the contracts). What stays with the application is
     *   policy - whether opening also selects, how many documents may be open, what a close refuses.
     * - THE APPLICATION'S FACT, not the window's: this answers the host it constructed, whether or not that host has
     *   taken the central area yet. "Which host is this window presenting documents with right now" is
     *   `MainWindow::centralDocumentHost()` - the same object once it installs, null before (adoption, see
     *   MainWindow).
     *
     * @return The host, owned by this application and following its lifetime; nullptr when the main window has no dock
     *         panel manager to install the document container into (the window itself is always built).
     */
    rptr<CentralDocumentHost> centralDocumentHost() const;

    /**
     * @brief Returns the startup frame, or nullptr when none is shown.
     *
     * Non-null from construction to startupEnd() when the configured frame is enabled; a host can use it to update the
     * frame's content itself, though the framework and the application normally report through StartupProgress.
     *
     * @return The startup frame, or nullptr.
     */
    rptr<BootSplash> bootSplash() const;

    /**
     * @brief Returns the progress presenter the status bar hosts, or nullptr before the window was built.
     *
     * @details
     * - The application owns the status bar's progress item, and the LIST of running tasks is a presentation a
     *   product provides. This accessor is the seam between the two: a product connects ProgressPresenter::tasks_requested
     *   to whatever opens its task list, so the framework never names a shell command.
     * - Borrowed: the presenter is a UIElement whose native widget belongs to the status bar, and it destroys itself with
     *   that widget. Do not keep it past the window's lifetime.
     *
     * @return The presenter, or nullptr when the window (and with it the status bar) was not created.
     */
    rptr<ProgressPresenter> progressPresenter() const;

  public:
    /**
     * @brief Emitted whenever the effective theme changes.
     *
     * Handlers are invoked on the GUI thread only; the parameter is the
     * newly effective theme.
     */
    Signal<Theme> theme_changed;

  protected:
    std::unique_ptr<UserIO> createUserIO() override;

    /**
     * @brief Phase three of the boot: takes the startup frame away and shows the main window for the first time.
     *
     * This is where the main window appears: while the boot runs it was created but not shown (see startupStart()),
     * so the user's first sight of it is the finished window. Nothing inside it is left unfinished: a render view
     * attached during loading has its device and pipelines up but no frame yet, and the first frame lands a moment
     * later, in the event loop run() owns. That gap is the render view's own business, not the boot's - the view keeps
     * its native surface off screen until a frame is in it (see RenderControl), so the area it occupies shows the plain
     * widget background until the picture arrives, and showing the window can never reveal an empty native window.
     *
     * The frame, when there is one, was the only window up during the boot: this phase shows the main window first and
     * then destroys the frame, so what the user sees next is the finished window. The boot ends when its work is done -
     * the framework's plugin load and the host's own startup work - and neither the frame nor the framework can guess
     * that moment, which is why taking the frame down belongs to this phase and not to a timer.
     *
     * The startup progress sink is still alive here: the framework destroys it right after this phase returns, which is
     * what lets the boot report its last stage from inside this one. The main window is raised and activated as the
     * frame goes, because a stay-on-top frame is shown without activating the process and the window would otherwise
     * stay under whatever was in front when it appeared.
     *
     * Idempotent, as the phase's contract asks: the boot ends with the first call, and a second one (a host that drives
     * its own boot, a test) does nothing at all.
     */
    vn::async::Task<void> startupEnd() override;

    /**
     * @brief Phase one of the boot: shows the startup frame the configuration asked for, and returns once it has painted.
     *
     * The frame is the only window this puts up: the main window is created by the constructor but shown by
     * startupEnd(), at the end of the boot - so what the user sees while the boot runs is one frame that reports,
     * never a window that is still growing its ribbon. What the old shape was protecting (the main window having a
     * native handle before the plugins load) does not need the window on screen: the render surface is embedded in a Qt
     * window container whose embedded QWindow has a native handle of its own (measured on X11/WSLg 2026-09-26: the
     * backend attached with the main window still hidden, and the first frame landed right after startupEnd()
     * showed it).
     *
     * A boot without a frame shows nothing, so it has nothing to wait for and returns at once. A frame is waited for
     * because showing a window only asks the window system to map it: the notice that it is on screen reaches it
     * through the event loop (see Window::hasPainted()), and dispatching that is what this phase suspends for - the loop
     * keeps turning, which is the whole point of the async shape. A deadline is the backstop for a window system that
     * never reports a window as visible: the boot moves on and says so.
     */
    vn::async::Task<void> startupStart() override;

    /**
     * @brief Reports a failed boot to the user: shows the reason in a modal error box before the process exits.
     *
     * @details
     * - A failed boot never reaches `startupEnd()`, so the main window is still hidden: the box's owner is the
     *   startup frame when one is up, otherwise the (still hidden) main window.
     * - Runs on the application thread while the loop turns, so the box runs modally; the process exits as soon as
     *   it is dismissed.
     *
     * @param reason Failure text; an empty reason shows the generic startup-failure sentence.
     */
    void startupFailed(const String& reason) override;

  private:
    /**
     * @brief Creates what the application is made of: the startup frame when \a splash enables it, then the main window with the framework's progress bar in
     *   its status bar. Called by the constructor once the Qt application object and the user IO are up; nothing here is shown - the frame goes up in
     *   startupStart(), the window in startupEnd().
     *
     * @param splash Startup frame configuration; a disabled frame creates none.
     */
    void createWindows(const SplashConfig& splash);

    void applyTheme(Theme theme);
};

VN_APPFWGUI_NS_END

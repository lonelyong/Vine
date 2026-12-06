#pragma once

#include <memory>
#include <optional>
#include <span>

#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

class ConsolePanel;

/**
 * @brief UserIO that shows its output and prompts in a ConsolePanel.
 *
 * The panel is not owned here: whoever builds the user interface creates and docks it and binds it through
 * setConsolePanel(), and may unbind it again. Without a panel the output is dropped and a waiting read cannot be answered,
 * so a host that wants its input prompts to work has to bind one - GuiApplication::createUserIO() returns this class by
 * default, and the host that builds the console (the application shell) binds it itself.
 *
 * Every touch of the panel is marshalled to the application thread, because the entry points may be called from any
 * thread (see UserIO). The panel may also be destroyed before a marshalled call runs, which is why the calls are guarded
 * and a write into a dead panel is a no-op instead of a crash.
 *
 * The state and the helpers behind it live in the implementation, so the layout of this class does not change when they
 * do.
 */
class VN_APPFW_API VisualUserIO : public UserIO {
  public:
    /**
     * @brief Reports whether this host can ask the user for input.
     *
     * @details
     * - A windowed process USUALLY has a person in front of it, so the answer defaults to true; a host driven without
     *   one (an agent driving the GUI, an automated run) calls setNonInteractive(), and a console implementation reads
     *   its terminal instead.
     *
     * @return true unless the host declared itself non-interactive.
     */
    bool isInteractive() const override;

    /**
     * @brief Forces the non-interactive answer regardless of the window being shown.
     *
     * @details
     * - The same fact the console host exposes as `ConsoleUserIO::setNonInteractive()`: a rule keyed on
     *   `isInteractive()` - whether a quit request may be asked, for example - must fire for a GUI nobody is watching.
     * - A non-interactive host still shows prompts; it reports that nobody can answer them, so a read that would wait
     *   for a person is refused instead.
     * - Call before the loop starts, or from the application thread.
     *
     * @param non_interactive true when no person can answer; false restores the default.
     */
    void setNonInteractive(bool non_interactive);

    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(VisualUserIO);

  public:
    VisualUserIO();
    ~VisualUserIO() override;

  public:
    /**
     * @brief Binds the panel the output and the prompts go to.
     *
     * Binding a panel drops the handlers of the panel that was bound before, so binding the same panel twice does not
     * dispatch an entered line twice. A read that is waiting is released by the change as well: its prompt was shown on
     * the panel being replaced, and re-showing it would mean retaining the whole read request - the command sees
     * `nullopt` and may ask again.
     *
     * @param console Panel to show the output and the prompts in, or nullptr to unbind.
     */
    void setConsolePanel(ConsolePanel* console);

    void setCommandManager(vn::appfw::CommandManager* manager) override;

  public:
    virtual void putString(const String& str) override;
    virtual void clear() override;
    virtual void cancelPendingInput() override;

    /**
     * @brief Reports whether a read - a prompt or the parameter form - is waiting for the user.
     *
     * @return true while the interaction slot is claimed.
     */
    bool hasPendingInput() const override;

    virtual vn::async::Task<std::optional<String>>        getStringAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<int>>           getIntAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<double>>        getDoubleAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<math::Point3d>> getPoint3dAsync(const String& prompt = {}) override;

    virtual vn::async::Task<std::optional<std::filesystem::path>> getFileAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    virtual vn::async::Task<std::optional<PathList>>              getFilesAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    virtual vn::async::Task<std::optional<std::filesystem::path>> getDirAsync(const String& prompt = {}, const DirReadOptions& options = {}) override;

    /**
     * @brief Collects a command's parameters in a single modeless dialog.
     *
     * @details
     * - Overrides the console behaviour of the one "collect the parameters" seam: a windowed host shows the whole
     *   declaration at once (`CommandParameterDialog`), instead of prompting item by item. A command-bearing control
     *   and a command resumed on a worker both come through here; neither opens a form of its own.
     * - The form occupies the same single interaction slot as every other read: a second collection while one is open
     *   answers `std::nullopt`, and `cancelPendingInput()` (or the application shutting down) releases the waiter and
     *   closes the form. The caller stays interactive while the form is up - it is not a nested event loop.
     * - Runs on the application thread; a caller on another thread falls back to the console-panel prompts, which
     *   marshal each read themselves.
     */
    virtual vn::async::Task<std::optional<vn::appfw::CommandArguments>>
        readInputAsync(const String& command, const String& title, std::span<const vn::appfw::CommandParameterSet> sets) override;
    virtual vn::async::Task<std::optional<PathList>>              getDirsAsync(const String& prompt = {}, const DirReadOptions& options = {}) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFWGUI_NS_END

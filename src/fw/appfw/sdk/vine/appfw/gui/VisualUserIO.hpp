#pragma once

#include <memory>
#include <optional>
#include <span>

#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/appfw_global.hpp>
#include <vine/Ptr.hpp>

VN_APPFWGUI_NS_BEGIN

class ConsolePanel;
class CommandInputFormRegistry;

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
    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(VisualUserIO);

  public:
    VisualUserIO();
    ~VisualUserIO() override;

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

    /**
     * @brief Binds the table of product-supplied forms the collector consults before the generated one.
     *
     * @details
     * - The application owns the table and binds it once, right after it creates this IO (GuiApplication::createUserIO());
     *   a product never binds one.
     * - Borrowed, and read only while a read is being collected. An unbind (nullptr) restores the generated form for
     *   every command.
     *
     * @param registry The host's input-form table, or nullptr to unbind.
     */
    void setCommandInputFormRegistry(CommandInputFormRegistry* registry);

    void setCommandManager(rptr<vn::appfw::CommandManager> manager) override;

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

    virtual vn::async::Task<std::optional<String>>        askStringAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<int>>           askIntAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<double>>        askDoubleAsync(const String& prompt = {}) override;
    virtual vn::async::Task<std::optional<math::Point3d>> askPoint3dAsync(const String& prompt = {}) override;

    virtual vn::async::Task<std::optional<std::filesystem::path>> askFileAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    virtual vn::async::Task<std::optional<PathList>>              askFilesAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    virtual vn::async::Task<std::optional<std::filesystem::path>> askDirectoryAsync(const String& prompt = {}, const DirectoryReadOptions& options = {}) override;
    virtual vn::async::Task<std::optional<PathList>>              askDirectoriesAsync(const String& prompt = {}, const DirectoryReadOptions& options = {}) override;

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
     * - May be called from any thread: the form's show is posted to the application thread and the caller resumes with
     *   the answer, so a command that asks after a worker hop gets the same form a click gets. With no event loop to
     *   show it on, the read answers `std::nullopt` instead of waiting for an answer nobody could give.
     */
    virtual vn::async::Task<std::optional<vn::appfw::CommandArguments>>
        readInputAsync(const String& command, const String& title, std::span<const vn::appfw::CommandParameterSet> sets) override;

    /**
     * @brief Collects a command's input from a request, preferring a registered product form over the generated one.
     *
     * @details
     * - Resolves the form on the application thread: a form registered for the request's command (through the bound
     *   `CommandInputFormRegistry`) when it builds one, else the generated `CommandParameterDialog`.
     * - The three-parameter overload forwards here with an empty target, so the console fallback and the visual
     *   collector answer through one code path.
     *
     * @param request What to ask, for which command, and about which target.
     * @return The arguments to append, or `std::nullopt` when the user cancelled or the slot was busy.
     */
    virtual vn::async::Task<std::optional<vn::appfw::CommandArguments>> readInputAsync(const vn::appfw::CommandInputRequest& request) override;

  private:
    /// The picker's filter string for a file read: named groups when `filters` is non-empty, else the flat rule.
    static String pickerFilterText(const FileReadOptions& options);

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFWGUI_NS_END

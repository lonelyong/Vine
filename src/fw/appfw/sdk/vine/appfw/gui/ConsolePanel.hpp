#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <vine/Signal.hpp>

#include <vine/appfw/CommandDeclaration.hpp>

#include "ConsoleTheme.hpp"
#include "Control.hpp"

class QWidget;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief A command candidate offered by the console completion popup.
 */
struct ConsoleCommandEntry {
    /// Command name (target of the aliases).
    String name;
    /// Short human-readable description (may be empty).
    String description;
    /// Aliases resolving to this command (may be empty).
    std::vector<String> aliases;
    /// Owning plugin name shown as "source: name" (empty = host commands).
    String source;
    /// Declared parameter sets cached at registration (empty when the command declares none).
    ///
    /// Completion reads this to offer `--name` / `-s`, a Choice parameter's values and a File or
    /// Directory parameter's paths; the same table dispatch validates against, so a suggestion is a
    /// spelling the parser accepts.
    std::vector<CommandParameterSet> parameter_sets;
};

/**
 * @brief What the input line is asking for while a read waits for an answer.
 *
 * Only the shape of the offer: which dialog to open and how many answers are accepted. What a picked value has to look
 * like (extensions, existence) stays with the caller that asked for it - the panel never validates anything.
 */
enum class ConsoleInputKind : std::uint8_t
{
    None,       // A plain read: no picker.
    File,       // One file.
    Files,      // One or more files.
    Directory,  // One directory.
    Directories,// One or more directories.
    SaveFile    // One file the read writes: the picker is a save dialog.
};

/**
 * @brief The picker the input line offers while a read waits.
 */
struct ConsoleInputAction {
    /// What to pick; None removes the offer again (which is what a finished read does).
    ConsoleInputKind kind{ ConsoleInputKind::None };
    /// Name filter handed to the dialog as it stands, e.g. "Mesh file (*.stl *.obj);;All files (*)"; empty = no filter.
    /// This string is built by the caller - the panel passes it through without looking inside.
    String filter;
    /// Hover text and accessible name of the button, e.g. "Choose a file... (.stl .obj, multiple allowed)".
    String tooltip;
};

/**
 * @brief One entry of the console output's context menu.
 *
 * @details
 * - A non-empty `submenu` makes the entry a submenu; `on_trigger` and `checked` are then unused.
 * - A present `checked` makes the entry checkable and shows a check mark when true; absent leaves a plain action.
 * - Entries are transient: the panel renders them into native actions for one menu open and discards them.
 */
struct ConsoleMenuEntry {
    /// Display text (already translated).
    String text;
    /// Checkable state when it has a value; nullopt leaves a plain action.
    std::optional<bool> checked;
    /// Invoked on the application thread when a non-submenu entry is chosen.
    std::function<void()> on_trigger;
    /// Child entries; non-empty makes this entry a submenu.
    std::vector<ConsoleMenuEntry> submenu;
};

/**
 * @brief Console panel: read-only output view plus a command input line.
 *
 * Pure UI: it renders output with semantic coloring, collects a line of input,
 * offers up/down history and Tab completion, and reports Enter/Escape through
 * signals. It knows nothing about commands or business logic.
 *
 * Completion fills the line and never runs anything: Tab, and a click on a suggestion in the popup, complete the
 * candidate into the input line, while Enter runs the line exactly as typed and never applies a suggestion - so the
 * command that runs is always the one the user can read.
 *
 * A read that wants a path can also be answered by picking it: setInputAction() puts a small picker button inside the
 * input line, and what it picks is written into that line as text - so the picker only ever saves typing, and whatever
 * the user finally submits goes through the same signal and the same validation as a typed line.
 */
class VN_APPFW_API ConsolePanel : public Control {
    VN_OBJECT_META_DECL

  public:
    explicit ConsolePanel(QWidget* parent = nullptr);
    ~ConsolePanel() override;

  public:
    /**
     * @brief Appends a message of the given type to the output view.
     */
    void append(ConsoleMessageType type, const String& text);

    /**
     * @brief Clears all output.
     */
    void clear();

    /**
     * @brief Starts a prompt: shows the prompt text, sets the input line and focuses it.
     *
     * @details
     * - The line answers something until endInput(), so what it submits is neither command history nor a command to
     *   complete: a recalled file path would otherwise come back through Up as if it were something to run.
     * - Only the caller knows this, and it says so by calling this function; the panel never infers it from the text.
     *
     * @param prompt       Prompt text to show in the output view.
     * @param initial_text Text to put into the input line; a re-prompt passes what the user just typed, so a rejected
     *                     answer does not have to be typed again.
     */
    void beginInput(const String& prompt, const String& initial_text = {});

    /**
     * @brief Ends the prompt: the input line is a command line again.
     *
     * @details
     * - beginInput() and this function bound the answering state, so history, completion and the picker belong to the
     *   read that asked and never outlive it.
     * - Called when that read ends, whether it was answered or cancelled.
     */
    void endInput();

    /**
     * @brief Clears the input line only.
     */
    void clearInput();

    /**
     * @brief Sets the picker the input line offers, or removes it.
     *
     * The offer is not part of the panel's own state machine: whoever waits for the answer (a UserIO implementation)
     * sets it when the read starts and clears it when the read ends, so a button can never outlive its prompt.
     *
     * @param action Picker to offer; an action with kind == None (the default) removes the button and the highlight.
     */
    void setInputAction(const ConsoleInputAction& action);

    /**
     * @brief Sets the candidate commands used by completion and the popup.
     *
     * @param entries Candidate commands.
     */
    void setCommandEntries(const std::vector<ConsoleCommandEntry>& entries);

    /**
     * @brief Sets the provider of extra entries for the output view's context menu.
     *
     * @details
     * - Called on the application thread each time the output context menu opens; the returned entries are appended
     *   after the built-in read-only actions and Clear, separated by a divider.
     * - An empty provider (or an empty result) leaves only the built-ins; the input line keeps its own edit menu.
     * - The provider is stored until replaced or cleared; clear it before anything it captures goes away.
     *
     * @param provider Callback returning the entries for one open; empty restores built-ins only.
     */
    void setOutputContextMenuProvider(std::function<std::vector<ConsoleMenuEntry>()> provider);

    /**
     * @brief Sets the color scheme.
     */
    void setTheme(const ConsoleTheme& theme);

    /**
     * @brief Returns the current color scheme.
     */
    const ConsoleTheme& theme() const;

    /**
     * @brief Reports the display columns the output view offers the layout.
     *
     * @details
     * - The panel is fixed-pitch (the constructor sets the platform's fixed font on the output and the input line), so
     *   one `M` advance is one cell and a CJK glyph renders two cells - the display-column width the text renderer
     *   counts.
     * - Read at append time: a scrollbar or a resized window changes the viewport, and a result is laid out for the
     *   width it lands in.
     *
     * @return Columns in the output viewport, or the documented default when it has no usable width yet.
     */
    std::size_t columns() const;

    /// Fired when the user submits a line (Enter).
    vn::Signal<const String&> line_entered;

    /// Fired when the user presses Escape.
    vn::Signal<> escape_pressed;

  private:
    /**
     * @brief Applies the ConsoleTheme matching the current application theme.
     */
    void applyAppTheme();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END

#pragma once
#include "appfw_global.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/CommandInputRequest.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/async/Task.hpp>
#include <vine/math/Point3.hpp>
#include <vine/Ptr.hpp>

VN_APPFW_NS_BEGIN

class CommandManager;

namespace detail
{

/**
 * @brief One named suffix group of a file / source prompt: an entry of the picker's type list.
 *
 * @details
 * - `extensions` holds at least one suffix; a format with no file suffix contributes no filter.
 * - When a read's `filters` is non-empty the prompt presents them in order (the first is the default) and the union
 *   of their extensions is the accepted suffix set - replacing the flat `extensions` field (`appfw-userio.md` F3).
 */
struct VN_APPFW_API FileFilter {
    /// Name shown for the group (e.g. the format's name).
    String label;
    /// Accepted extensions for this group (`stl`, not `.stl`); at least one.
    std::vector<String> extensions;
};

/**
 * @brief What a file read accepts.
 *
 * The options are a requirement, not advice a caller applies afterwards: an implementation checks them itself, because
 * only it knows how to ask again - a console repeats the prompt, a headless run reports the reason and gives up.
 */
struct VN_APPFW_API FileReadOptions {
    /// Accepted extensions, compared case-insensitively against the end of the file name: "stl", ".stl" and "*.stl"
    /// all mean the same thing, and a multi-part one ("tar.gz") works too. Empty = no restriction.
    ///
    /// This is the RULE, not a caption: every implementation enforces it (a headless run has no picker at all and
    /// still refuses a wrong suffix), so it stays a structured list instead of a display string. A visual picker
    /// builds its Qt filter from it and captions the group itself.
    std::vector<String> extensions;
    /// Whether the path has to be there already. The negation is the "save as" case - `require_existing = false`
    /// reads as "an existing file is not required", where a name like `must_exist = false` could be misread as "the
    /// path must NOT exist".
    bool require_existing{ true };
    /// Path to start from: a visual implementation pre-fills its input line with it, a headless one only mentions it.
    /// A path (like what these reads return), not pre-formatted text - it is shown, not parsed.
    std::filesystem::path suggested_path;
    /// Named suffix groups the prompt presents as its type list (first = default). When non-empty the union of their
    /// extensions is the accepted suffix set instead of `extensions`.
    std::vector<FileFilter> filters;
};

/**
 * @brief What a directory read accepts.
 *
 * A directory has no extension, so the extension list has no counterpart here - which is why this is a type of its own
 * instead of a kind flag on FileReadOptions.
 */
struct VN_APPFW_API DirectoryReadOptions {
    /// Whether the directory has to be there already; false is the "create it there" case.
    bool require_existing{ true };
    /// Path to start from, with the same meaning as FileReadOptions::suggested_path.
    std::filesystem::path suggested_path;
};

/**
 * @brief What a source read accepts: the file medium's picker hints.
 *
 * @details
 * - A source read is medium-neutral: a host with a medium chooser overrides askSourceAsync() and may ignore these
 *   fields; the base implementation (the local file picker) honours them, and `extensions` filters the dialog while
 *   `require_existing = false` shows the save polarity.
 * - There is no `suggested_path`: a suggestion is a path, and a path is a fact of the file medium only.
 */
struct VN_APPFW_API SourceReadOptions {
    /// Accepted extensions for the local file picker; empty = no restriction.
    std::vector<String> extensions;
    /// Whether the named file has to exist already; false is the "save as" case.
    bool require_existing{ true };
    /// Named suffix groups the prompt presents as its type list (first = default). When non-empty the union of their
    /// extensions is the accepted suffix set instead of `extensions`.
    std::vector<FileFilter> filters;
};

} // namespace detail

/**
 * @brief Interaction surface of a running command: output, questions and path reads.
 *
 * @details
 * - Every entry may be called from any thread; an implementation marshals what has to reach its own
 *   thread, so a command that resumed on a worker writes and asks safely.
 * - At most one read waits for the user at a time; a second one answers std::nullopt immediately.
 * - The headless and the visual backend share the path validation and the prompt wording, so the same
 *   answer is refused with the same words in both.
 *
 * @warning
 * - A command parked on a read holds no cancellation token, so a host that is going down unblocks it with
 *   cancelPendingInput() before it drains the command chains (Application::shutdown() does).
 * - An implementation's destructor must release the read it is still waiting for: the waiter lives in a
 *   coroutine frame, and destroying the event under it is undefined.
 */
class VN_APPFW_API UserIO : public Object {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Paths a user handed over in one answer.
     *
     * A read that accepts several paths answers with one of these. The text is split on ';' (a character a Windows file name
     * cannot contain) and every entry has to pass on its own, so the list is never a partial success.
     */
    using PathList = std::vector<std::filesystem::path>;

    /**
     * @brief What a file read accepts; the type of the `options` parameter of the file reads below.
     *
     * Named here rather than free in the namespace: these are the parameter types of this class' reads and of nothing
     * else, which is how the rest of this framework spells a class' own options (MeshLoader::Options, InputBox::Field),
     * and it keeps a name as generic as "extensions" out of `vn::appfw`.
     *
     * Defined in the detail namespace instead of lexically nested, because the `options = {}` defaults below need the
     * type's default member initializers at class scope, and Clang and GCC both refuse to use those of a class nested
     * in the class that declares the default argument (only MSVC accepts the nested form). The alias keeps the
     * `UserIO::FileReadOptions` spelling and the aggregate layout; see detail::FileReadOptions for the fields.
     */
    using FileReadOptions = detail::FileReadOptions;

    /**
     * @brief What a directory read accepts; the type of the `options` parameter of the directory reads below.
     *
     * A sibling of FileReadOptions, defined in detail for the same reason; see detail::DirectoryReadOptions for the fields.
     */
    using DirectoryReadOptions = detail::DirectoryReadOptions;

    /**
     * @brief What a source read accepts; the type of the `options` parameter of askSourceAsync().
     *
     * A sibling of FileReadOptions holding only the picker hints the base (file-medium) implementation reads; see
     * detail::SourceReadOptions for the fields.
     */
    using SourceReadOptions = detail::SourceReadOptions;

    /**
     * @brief One named suffix group of a file / source prompt; the element type of `FileReadOptions::filters`.
     *
     * See detail::FileFilter for the fields and the contract.
     */
    using FileFilter = detail::FileFilter;

  public:
    /**
     * @brief Constructs the base; an implementation adds the interaction state it needs.
     *
     * The base itself holds only the command-manager binding, which starts empty (see setCommandManager).
     */
    UserIO();

  public:
    /**
     * @brief Writes a line of output to the user.
     *
     * This is the output path of a running command, so it may be called from any
     * thread: a command resumes on the thread that completed whatever it awaited
     * (a timer, an IO read), not necessarily the thread that started it. An
     * implementation that owns a UI object has to marshal to its own thread;
     * ConsoleUserIO and VisualUserIO both do.
     *
     * @param str Text to append as one line.
     */
    virtual void putString(const String& str) = 0;

    /**
     * @brief Clears all previously written output.
     *
     * The base implementation does nothing; visual implementations clear their
     * console panel and headless implementations clear the terminal.
     *
     * @note Like putString(), this may be called from any thread.
     */
    virtual void clear();

    /**
     * @brief Asynchronously requests a string from the user.
     *
     * @param prompt Prompt text shown to the user.
     * @return A task yielding the entered string, or std::nullopt if cancelled.
     *
     * @note Only one read may wait for the user at a time: while one is pending, the
     *       other askXxxAsync() entries complete immediately with std::nullopt and
     *       log a warning. The console shows a single prompt, and two waiting reads
     *       would otherwise share one completion signal and each other's result.
     */
    virtual vn::async::Task<std::optional<String>> askStringAsync(const String& prompt = {}) = 0;

    /**
     * @brief Asynchronously requests an integer from the user.
     *
     * @param prompt Prompt text shown to the user.
     * @return A task yielding the entered value, or std::nullopt if cancelled or
     *         if the text is not an integer in the range of int.
     */
    virtual vn::async::Task<std::optional<int>> askIntAsync(const String& prompt = {}) = 0;

    /**
     * @brief Asynchronously requests a double from the user.
     *
     * @param prompt Prompt text shown to the user.
     * @return A task yielding the entered value, or std::nullopt if cancelled.
     */
    virtual vn::async::Task<std::optional<double>> askDoubleAsync(const String& prompt = {}) = 0;

    /**
     * @brief Asynchronously requests a 3D point from the user.
     *
     * @param prompt Prompt text shown to the user.
     * @return A task yielding the picked point, or std::nullopt if cancelled.
     */
    virtual vn::async::Task<std::optional<math::Point3d>> askPoint3dAsync(const String& prompt = {}) = 0;

    /**
     * @brief Sets the command manager that idle input is dispatched to.
     *
     * Called once while the application starts up, before any worker thread can
     * reach the IO; an implementation that caches command metadata is expected to
     * refresh it here and whenever CommandManager::commands_changed() fires.
     *
     * @param manager Command manager, or nullptr to unbind.
     */
    virtual void setCommandManager(rptr<CommandManager> manager);

    /**
     * @brief Cancels the read that is currently waiting for user input, if any.
     *
     * A command awaiting one of the askXxxAsync() reads stays parked until the user
     * answers; cancelling the command chain cannot reach it, because the read owns no
     * cancellation token. Hosts that are going down therefore have to unblock the
     * interaction explicitly (Application::shutdown() does, right before it drains
     * the command chains); the pending read is then released, and it answers std::nullopt
     * unless an answer had already arrived.
     *
     * May be called from any thread, including one whose event loop has already
     * stopped: an implementation must make the waiting read return without touching
     * any UI it may own.
     *
     * The base implementation does nothing: an implementation whose read cannot be
     * unblocked must not pretend otherwise.
     *
     * @note Declared after every other virtual on purpose: an implementation compiled
     *       against an older header keeps the index of the slots it already used, so
     *       adding this entry only affects the new slot.
     */
    virtual void cancelPendingInput();

    /**
     * @brief Asynchronously requests one file from the user.
     *
     * @param prompt  Prompt text shown to the user; the implementation may add the accepted formats to it.
     * @param options What to accept: extensions, existence, and the path to start from.
     * @return A task yielding the path, or std::nullopt if cancelled, if the input did not fit the options, or if the
     *         implementation has no way to ask (see the note below).
     *
     * @note Like every read, only one may wait for the user at a time, and the entry points may be called from any
     *       thread. An implementation that cannot offer a picker or a line input gives std::nullopt and logs a warning
     *       instead of pretending the path was read; both implementations in this framework offer it.
     *
     * @note Declared after every other virtual, like cancelPendingInput(): this group only ever grows at the end, so a
     *       plugin compiled against an older header keeps the slots it already used.
     */
    virtual vn::async::Task<std::optional<std::filesystem::path>> askFileAsync(const String& prompt = {}, const FileReadOptions& options = {});

    /**
     * @brief Asynchronously requests one or more files from the user.
     *
     * @param prompt  Prompt text shown to the user.
     * @param options What to accept; applied to every entry.
     * @return A task yielding at least one path, or std::nullopt if cancelled or if any entry was refused.
     *
     * @note Several paths are typed in one line, separated by ';' - see PathList for why that character.
     */
    virtual vn::async::Task<std::optional<PathList>> askFilesAsync(const String& prompt = {}, const FileReadOptions& options = {});

    /**
     * @brief Asynchronously requests one directory from the user.
     *
     * @param prompt  Prompt text shown to the user.
     * @param options What to accept: existence and the path to start from.
     * @return A task yielding the path, or std::nullopt if cancelled or if the input did not fit the options.
     */
    virtual vn::async::Task<std::optional<std::filesystem::path>> askDirectoryAsync(const String& prompt = {}, const DirectoryReadOptions& options = {});

    /**
     * @brief Asynchronously requests one or more directories from the user.
     *
     * @param prompt  Prompt text shown to the user.
     * @param options What to accept; applied to every entry.
     * @return A task yielding at least one path, or std::nullopt if cancelled or if any entry was refused.
     *
     * @note Several directories are typed in one line, separated by ';'.
     */
    virtual vn::async::Task<std::optional<PathList>> askDirectoriesAsync(const String& prompt = {}, const DirectoryReadOptions& options = {});

    /**
     * @brief Reports whether this implementation can ask the user for input.
     *
     * @details
     * - A command that prompts declares `CommandRequirements::interactive`, and the evaluator refuses it when the answer
     *   is false: a pipe, a batch run or a test fixture must fail with a reason instead of waiting forever on input
     *   nobody will type.
     * - The console implementation answers from the terminal (`isatty`), the GUI implementation always true, and the
     *   base answers false - "no console, no promise".
     * - Declared last, like the file dialogs, because a virtual added in the middle of this class moves every later slot
     *   (see the plugin ABI note).
     *
     * @return true when a read may prompt the user.
     */
    virtual bool isInteractive() const
    {
        return false;
    }

    /**
     * @brief Collects the parameters of one command from the user, as one interaction.
     *
     * @details
     * - This is the ONE "ask for all parameters" seam: a GUI host shows a single dialog built from the declaration
     *   (`CommandParameterDialog`), a console host prompts for the parameters the answer still lacks. Which one happens
     *   is the IMPLEMENTATION's business (a dialog is not an open dialog, a prompt is not a form), so the caller states
     *   only the declaration and a command body never touches a widget.
     * - The answer is the arguments to APPEND to the call: the set discriminant (when the set is not the default one)
     *   plus `--name value` pairs. The caller merges them with what it already has and lets dispatch validate once, so
     *   this method keeps no grammar of its own.
     * - The default implementation is the console behaviour: it prompts every parameter of the chosen set that the
     *   answer does not already carry, in declaration order, through the single-item reads. A host that can present the
     *   whole set at once overrides it.
     * - A host shows/asks what the CALLER asked about: `executeCommandFromUi()` passes the full declaration, while the
     *   dispatcher passes only the parameters still missing. An implementation does not second-guess that.
     *
     * @param command Command name, for a dialog title and diagnostics.
     * @param title   Human-readable title (a description) for a dialog; a host falls back to a generic one when empty.
     * @param sets    The parameter sets to collect; a caller that already selected the set passes just that one.
     * @return The arguments to append, or `std::nullopt` when the user cancelled.
     *
     * @note Declared after isInteractive() on purpose: appending a virtual keeps the slot indices of implementations
     *       compiled against an older header. Application (GUI) thread only when a dialog is shown; the implementation
     *       marshals when it has to.
     */
    virtual vn::async::Task<std::optional<CommandArguments>>
        readInputAsync(const String& command, const String& title, std::span<const CommandParameterSet> sets);

    /**
     * @brief Returns whether a read is waiting for the user right now.
     *
     * @details
     * - This is the INTERACTION SLOT's own state, and the pair is deliberate: `cancelPendingInput()` releases whatever
     *   this answers true for, so one noun ("pending input") names the fact and the verb that ends it.
     * - An entry that is about to start a command asks it first, so a second form is not opened over the first: the slot
     *   would refuse the second read three steps away, and the command would surface as "Command cancelled".
     * - It is deliberately narrower than "a command is running": a host with one interaction slot can still start a
     *   command that never asks anything, and the serialization gate - not this query - decides what may run beside
     *   what. A caller that refuses on "something is running" is answering a question the gate already answers.
     * - The question is ADVISORY at the entry: the slot stays the authority, so a caller that asks and then finds the
     *   slot taken by a concurrent read still gets a refusal - it just comes from `readInputAsync()` instead of here.
     * - May be called from any thread: an implementation reports its own slot state under whatever lock guards it.
     *
     * @return true while a read waits for the user's answer.
     * @note Declared after readInputAsync() for the same reason as every other appended entry: implementations compiled
     *       against an older header keep the slot indices they already used.
     */
    virtual bool hasPendingInput() const = 0;

    /**
     * @brief Collects one command's input from a request that also names the dispatch target.
     *
     * @details
     * - The request form of the one "collect the command's parameters" seam. It exists beside the
     *   `(command, title, sets)` overload because a product's own form may need the document the dispatch resolved: a
     *   choice list that exists only while a particular document is open is a fact of the TARGET, not of the declaration.
     * - The default implementation forwards to the `(command, title, sets)` overload, so a host compiled against the older
     *   header keeps working, and an implementation that overrides only that one answers requests through it.
     * - The visual implementation prefers a registered `gui::CommandInputForm` for the command and falls back to the
     *   generated dialog; a headless implementation prompts item by item (through the forwarded overload).
     *
     * @param request What to ask, for which command, and about which target; the request borrows its declaration.
     * @return The arguments to append (discriminant + `--name value`), or `std::nullopt` when the user cancelled.
     *
     * @note Declared after every earlier virtual on purpose - including `hasPendingInput()` - so appending it keeps the
     *       slot indices of implementations compiled against an older header. A form is created and shown on the
     *       application thread; the implementation marshals when it has to.
     */
    virtual vn::async::Task<std::optional<CommandArguments>> readInputAsync(const CommandInputRequest& request);

    /**
     * @brief Asynchronously requests a document source from the user.
     *
     * @details
     * - MEDIUM-NEUTRAL: the base implementation delegates to the local file picker (`askFileAsync()` with the same
     *   `extensions` / `require_existing`) and answers `fileSource(chosen)` (a `file:` source). A host with a medium
     *   chooser overrides this to offer other schemes; every caller still receives one `DocumentSource`.
     * - The `Source` command parameter kind prompts through this entry with the parameter's picker hints, and an
     *   answer is handed to a command as `sourceText(source)`.
     *
     * @param prompt  Prompt text shown to the user.
     * @param options Picker hints the base (file-medium) implementation honours.
     * @return A task yielding the source, or std::nullopt if cancelled or if the implementation has no way to ask.
     *
     * @note Declared after every earlier virtual on purpose: appending a virtual keeps the slot indices of
     *       implementations compiled against an older header (see the plugin ABI note).
     */
    virtual vn::async::Task<std::optional<DocumentSource>> askSourceAsync(const String& prompt = {},
                                                                          const SourceReadOptions& options = {});

    /**
     * @brief Returns the bound command manager.
     *
     * @return The command manager, or nullptr if unbound.
     */
    rptr<CommandManager> commandManager() const;

    /**
     * @brief The Qt-style name filter one named group states: `"label (*.stl *.obj)"` (label omitted when empty).
     *
     * @details
     * - The group half of a picker's type list; the visual backend joins the non-empty answers with `;;` and appends
     *   the "All files" group (`appfw-userio.md` F3). Public because a PRODUCT-SUPPLIED form (`gui::CommandInputForm`)
     *   is a picker too: it renders the same group spelling instead of a second normalization rule (`G1`).
     *
     * @param filter Named group whose label and extensions are rendered.
     * @return The name filter, or an empty string when the group has no usable suffix.
     */
    static String filterGroupText(const FileFilter& filter);

  protected:
    /**
     * @brief Outcome of checking one text as a path.
     *
     * One answer, not two: an accepted text has a path and no message, a refused one has the reason and no path, so
     * `path.has_value()` is the question "was it accepted?" and there is no separate flag that could disagree with it.
     *
     * @note The message is the whole interaction contract on the headless side (it is the only thing the user sees) and
     *       the re-prompt text on the visual side, so both backends report the same words for the same refusal.
     */
    struct PathCheckResult {
        std::optional<std::filesystem::path> path;    // The accepted path; std::nullopt when the text was refused.
        String                               message; // Why it was refused; empty when path has a value.
    };

    /**
     * @brief Outcome of checking one text that may hold several paths (one per ';').
     *
     * The list counterpart of PathCheckResult: `paths.has_value()` is "was it accepted?", and an accepted answer is
     * never empty (a line with no entry is refused with the same reason as an empty single path).
     */
    struct PathLineCheckResult {
        std::optional<PathList> paths;   // The accepted paths, in the order typed; std::nullopt when refused.
        String                  message; // Why it was refused; empty when paths has a value.
    };

    /**
     * @brief Checks one text as a single path.
     *
     * Leading and trailing whitespace is ignored, and so is one pair of surrounding quotes, because a path copied out of a
     * file manager usually carries them ("C:\a b.stl"). Nothing else is rewritten: a relative path stays relative and is
     * resolved by the caller's working directory, like every other loader in this repository.
     *
     * @param text    Text to check.
     * @param options What the read accepts; extensions are ignored here.
     * @return The path and an empty message, or a reason the user is shown.
     */
    static PathCheckResult checkPath(const String& text, const FileReadOptions& options);

    /**
     * @brief Checks one text as a single directory.
     *
     * @param text    Text to check.
     * @param options What the read accepts.
     * @return The path and an empty message, or a reason the user is shown.
     */
    static PathCheckResult checkPath(const String& text, const DirectoryReadOptions& options);

    /**
     * @brief Checks one text as one or more paths separated by ';'.
     *
     * Empty entries are skipped, so a trailing or doubled ';' is harmless; the result keeps the order the user typed and
     * is not de-duplicated. The first entry that fails ends the check - the caller is shown one reason, not all of them.
     *
     * @param text    Text to check.
     * @param options What the read accepts; the extensions apply to every entry.
     * @return The paths in order and an empty message, or a reason the user is shown.
     */
    static PathLineCheckResult checkPathLine(const String& text, const FileReadOptions& options);

    /**
     * @brief Checks one text as one or more directories separated by ';'.
     *
     * @param text    Text to check.
     * @param options What the read accepts.
     * @return The paths in order and an empty message, or a reason the user is shown.
     */
    static PathLineCheckResult checkPathLine(const String& text, const DirectoryReadOptions& options);

    /**
     * @brief The accepted extensions of a file / source read: the union of the `filters`' extensions when `filters`
     *        is non-empty, otherwise the flat `extensions`.
     *
     * @details
     * - The one rule both the answer check and the prompt summary read (`appfw-userio.md` R7). A non-empty `filters`
     *   replaces the flat list rather than adding to it.
     *
     * @param filters    Named suffix groups of the read; may be empty.
     * @param extensions Flat accepted extensions; used when `filters` is empty.
     * @return The extensions to compare an answer against and summarize in a prompt.
     */
    static std::vector<String> acceptedExtensions(const std::vector<FileFilter>& filters, const std::vector<String>& extensions);

    /**
     * @brief Turns the accepted extensions into Qt-style patterns.
     *
     * Exists so that the pattern spelling ("*.stl") is normalized in exactly one place: a visual picker hands these to its
     * filter, and checkPath() matches with the same normalization.
     *
     * @param options Options whose extensions are converted.
     * @return One pattern per extension ("stl" and "*.stl" both become "*.stl"), in the order given.
     */
    static std::vector<String> filterPatterns(const FileReadOptions& options);

    /**
     * @brief Summarizes what a read accepts, for the prompt text.
     *
     * @param extensions Accepted extensions, if any.
     * @param multiple   Whether several paths may be given in one answer.
     * @return Text to place in the prompt - "(.stl .obj; separate several with ;)" - or an empty string when there is
     *         nothing to say.
     */
    static String requirementSummary(const std::vector<String>& extensions, bool multiple);

    /**
     * @brief Weaves a requirement summary into a prompt text.
     *
     * The summary goes before a trailing separator when the prompt has one ("Mesh file: " => "Mesh file(.stl): "),
     * because that is where a reader expects the qualification, and is appended otherwise.
     *
     * @param prompt  Prompt text as the caller wrote it.
     * @param summary Requirement summary from requirementSummary(), possibly empty.
     * @return The prompt to show; the input is returned unchanged when there is no summary to add.
     */
    static String promptWithRequirements(const String& prompt, const String& summary);

    /**
     * @brief Parses text as an integer that has to fit int.
     *
     * String::toInt() used to cast the saturated value, so text beyond the range of int wrapped
     * around (which is how a value typed into the former int8_t read came out negative); it
     * range-checks now, so this helper exists for one difference only: it leaves value untouched
     * when parsing fails, which the re-prompt paths rely on to keep what the user already had.
     *
     * @param text  Text to parse; leading whitespace is skipped and trailing characters after
     *              the number are accepted, exactly like toInt().
     * @param value Receives the parsed value on success, and is left untouched on failure.
     * @return true when text starts with an integer in the range of int.
     */
    static bool parseInt(const String& text, int& value);

    /**
     * @brief Parses text as a finite double.
     *
     * @details
     * - This is the rule both backends apply to a typed number: surrounding whitespace is ignored and `nan` / `inf` are
     *   refused, because `toDouble()` accepts them while a non-finite value would travel into geometry as a number every
     *   later comparison refuses.
     * - `value` is left untouched on failure, the same contract as parseInt().
     *
     * @param text  Text to parse.
     * @param value Receives the parsed value on success, and is left untouched on failure.
     * @return true when text is a finite number.
     */
    static bool parseDouble(const String& text, double& value);

    /**
     * @brief Parses text as a point written `x,y,z`.
     *
     * @details
     * - Every coordinate goes through parseDouble(), so the three values share the one "finite number" rule with the
     *   single-number read; a text that does not hold exactly three coordinates is refused.
     * - `value` is left untouched on failure.
     *
     * @param text  Text to parse.
     * @param value Receives the parsed point on success, and is left untouched on failure.
     * @return true when text holds three finite coordinates.
     */
    static bool parsePoint3d(const String& text, math::Point3d& value);

  private:
    rptr<CommandManager> command_manager_{ nullptr };
};

VN_APPFW_NS_END

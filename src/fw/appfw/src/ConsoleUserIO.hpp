#pragma once

#include <atomic>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>

#include <vine/appfw/ConsoleProgressReporter.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/async/AsyncManualResetEvent.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Headless UserIO: writes to stdout and reads from stdin.
 *
 * Each askXxxAsync() prints the prompt and yields the next line of stdin. The
 * reading itself happens on one background thread, because std::getline blocks and
 * cannot be interrupted: a command awaiting the line therefore stays cancellable,
 * so UserIO::cancelPendingInput() - and with it Application::shutdown() - makes the
 * read return std::nullopt instead of leaving that command parked, to be resumed
 * into a destroyed manager once the teardown is over.
 *
 * Lines typed while nothing was waiting are buffered and handed to the next read.
 * Only one read waits at a time, like every other implementation (see UserIO).
 *
 * One reader per process, too: stdin has a single owner, so an instance whose first read would have to start a second
 * reader refuses that read (`nullopt` plus an error in the log) instead of competing with the first for the same
 * lines. The reader thread itself lives until the stream ends.
 *
 * @note Exported although the class is appfw-private (this header lives in src/, not in sdk/): the headless progress
 * test constructs it directly to check what it writes to stdout, which needs the symbols in the shared library.
 */
class VN_APPFW_API ConsoleUserIO : public UserIO {
    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(ConsoleUserIO);

  public:
    ConsoleUserIO();
    ~ConsoleUserIO() override;

  public:
    void putString(const String& str) override;
    void clear() override;
    void cancelPendingInput() override;

    /**
     * @brief Reports whether a read is waiting on stdin.
     *
     * @return true while the interaction slot is claimed.
     */
    bool hasPendingInput() const override;

    /**
     * @brief True when stdin is a terminal; a pipe or a redirected stream answers false, so a prompting command is refused with a reason instead of waiting for
     *   input that will never arrive.
     *
     * @return true when a person may be asked through stdin.
     */
    bool isInteractive() const override;

    /**
     * @brief Reports the display columns of the terminal this process writes to.
     *
     * @details
     * - Asked of stdout, then stderr (`tool | less` has stdout on a pipe, but a person still reads the terminal), then
     *   the `COLUMNS` fallback; when none answers, the documented default width (80) keeps a pipe's or a CI log's
     *   output deterministic.
     * - A cheap query, not cached: a REPL asks once per result, so a resized window is honoured.
     *
     * @return The terminal's width in display columns, or the documented default.
     */
    std::size_t terminalColumns() const;

    /**
     * @brief Forces the non-interactive answer regardless of the terminal.
     *
     * @details
     * - A host that must not wait for a person (a batch run, `--non-interactive`) sets this before the loop starts.
     *   isInteractive() then answers false, and every read is refused immediately instead of parking on stdin.
     * - The flag is independent of the terminal: a TTY with this set behaves exactly like a pipe.
     *
     * @param non_interactive true to refuse reads and report a non-interactive host.
     */
    void setNonInteractive(bool non_interactive);

    /**
     * @brief Routes progress lines to stderr instead of stdout.
     *
     * @details
     * - A command's result goes to stdout; a progress line is a diagnostic. A CLI front end keeps the two streams apart
     *   so a script can capture the result and still show the progress.
     * - The default is stdout, which is what a headless tool and the progress tests read.
     *
     * @param to_stderr true to write progress on stderr.
     */
    void setProgressToStderr(bool to_stderr);

    /**
     * @brief Enables or disables progress lines.
     *
     * @details
     * - `--quiet` (and a JSON query) suppresses the lines; the command still reports progress to its ProgressHost.
     *
     * @param enabled true to print progress lines.
     */
    void setProgressEnabled(bool enabled);

    /**
     * @brief Enables or disables the human result channel (putString and clear).
     *
     * @details
     * - A format mode (`--json`) answers through its document and not through painted text, so it turns this channel
     *   OFF: nothing a command body prints reaches either stream, and the document is the run's only answer
     *   (`app-vntest-cli.md` F5). A command whose answer is text therefore declares it as an output.
     * - The default is on, writing to stdout, which is where a command's result goes in text mode; the progress lines
     *   have their own switch and stream (`setProgressEnabled`, `setProgressToStderr`).
     *
     * @param enabled true to print the human result text.
     */
    void setResultEnabled(bool enabled);

    vn::async::Task<std::optional<String>>        askStringAsync(const String& prompt = {}) override;
    vn::async::Task<std::optional<int>>           askIntAsync(const String& prompt = {}) override;
    vn::async::Task<std::optional<double>>        askDoubleAsync(const String& prompt = {}) override;
    vn::async::Task<std::optional<math::Point3d>> askPoint3dAsync(const String& prompt = {}) override;

    vn::async::Task<std::optional<std::filesystem::path>> askFileAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    vn::async::Task<std::optional<PathList>>              askFilesAsync(const String& prompt = {}, const FileReadOptions& options = {}) override;
    vn::async::Task<std::optional<std::filesystem::path>> askDirectoryAsync(const String& prompt = {}, const DirectoryReadOptions& options = {}) override;
    vn::async::Task<std::optional<PathList>>              askDirectoriesAsync(const String& prompt = {}, const DirectoryReadOptions& options = {}) override;

  private:
    /**
     * @brief State shared with the background reader thread. Both sides hold it through a shared_ptr, so the thread may still be blocked in std::getline after
     *   the ConsoleUserIO is gone without touching it.
     */
    struct StdinReader;

    /**
     * @brief Releases the interaction slot however the awaiting read ends, including a coroutine frame that is destroyed before it ever resumed.
     */
    struct ReadScope {
        ConsoleUserIO* self;

        ~ReadScope()
        {
            self->endRead();
        }
    };

    /**
     * @brief Claims the interaction slot, starting the reader thread on first use; false when another read is already waiting or when the destructor already
     *   closed the I/O.
     *
     * @return true when the slot is now this read's, false when the read must be refused.
     */
    bool beginRead();
    /**
     * @brief Releases the interaction slot.
     */
    void endRead() noexcept;
    /**
     * @brief Waits for the next line of stdin; std::nullopt when the read was cancelled or the stream ended.
     *
     * @param prompt Text printed before the read.
     * @return The line without its newline, or std::nullopt when nothing was read.
     */
    vn::async::Task<std::optional<String>> readLineAsync(const String& prompt);
    /**
     * @brief Reads one line and checks it as a single path; a refusal is printed and ends the read (no re-prompt: a script has nothing to retype).
     *
     * @param prompt   Text printed before the read.
     * @param options  What a path must look like (extensions, existing/absent, and so on).
     * @param directory true for a directory, false for a file.
     * @return The accepted path, or std::nullopt when the read was refused or cancelled.
     */
    vn::async::Task<std::optional<std::filesystem::path>> readPathAsync(const String& prompt, const FileReadOptions& options, bool directory);
    /**
     * @brief Reads one line and checks it as one or more ';'-separated paths, with the same report-and-stop behaviour.
     *
     * @param prompt  Text printed before the read.
     * @param options What every path must look like (extensions, existing/absent, and so on).
     * @return The accepted paths, or std::nullopt when the read was refused or cancelled.
     */
    vn::async::Task<std::optional<PathList>> readPathsAsync(const String& prompt, const FileReadOptions& options);
    /**
     * @brief Writes one line of output.
     *
     * Non-virtual on purpose: the progress reporter is a member, so it is still
     * writing while the rest of this object is being destroyed - a virtual call
     * there would dispatch to UserIO::putString(), which is pure.
     *
     * @param str Text of the line; a newline is appended.
     */
    void writeLine(const String& str);
    /**
     * @brief Writes one progress line to the stream this instance selected (stdout by default).
     *
     * @param str Text of the line; a newline is appended.
     */
    void writeProgressLine(const String& str);

  private:
    std::shared_ptr<StdinReader> reader_;
    /// Guards the interaction slot and closed_ (the reader's own start flag lives under
    /// StdinReader::mutex). Mutable because hasPendingInput() answers from a const query.
    mutable std::mutex state_mutex_;
    /// True while a read waits or unwinds; guarded by state_mutex_.
    bool slot_busy_{ false };
    /// True once the destructor started; a read that its cancellation resumes must not park again.
    /// Guarded by state_mutex_.
    bool closed_{ false };
    /// Forced non-interactive answer (`--non-interactive`); atomic because reads may resume on another thread.
    std::atomic<bool> non_interactive_{ false };
    /// Whether progress lines are printed at all.
    std::atomic<bool> progress_enabled_{ true };
    /// Whether progress lines go to stderr rather than stdout.
    std::atomic<bool> progress_to_stderr_{ false };
    /// Whether human result text (putString/clear) is printed at all; off under `--json`.
    std::atomic<bool> result_enabled_{ true };
    /// Guards the output streams so concurrent writers cannot interleave half a line.
    std::mutex output_mutex_;
    /// Prints the progress of a LongRunning command as throttled console lines:
    /// the headless counterpart of the GUI presenter, and the only consumer of
    /// the ambient progress registry in a host without a GUI.
    ///
    /// Declared last so it is destroyed first, while output_mutex_ is still usable.
    std::unique_ptr<ConsoleProgressReporter> progress_;
};

VN_APPFW_NS_END

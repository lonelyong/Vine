#include "ConsoleUserIO.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <Windows.h>
#include <io.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#include <vine/logging/Log.hpp>

#include "TextTable.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(ConsoleUserIO, UserIO)

namespace
{

/// Readers currently alive on stdin, across every ConsoleUserIO in the process.
///
/// stdin has one owner: a second reader competes with the first for the same lines, and both block in `getline` where
/// nothing can reach them. One reader per process is therefore the rule, and a read that would need a second one is
/// refused with an error instead of silently starting it. Sequential readers are ordinary - a reader ends at EOF or
/// after the line that follows the destructor's `stopping` flag, and this counter then drops back to zero.
std::atomic<int> s_live_readers{ 0 };

/**
 * @brief Returns the display columns a terminal handle reports, or 0 when it is not a console.
 */
#if defined(_WIN32)
std::size_t columnsOf(DWORD handle)
{
    const HANDLE console = GetStdHandle(handle);
    if (console == nullptr || console == INVALID_HANDLE_VALUE) {
        return 0;
    }
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(console, &info) == 0) {
        return 0;
    }
    // The WINDOW's width, not the buffer's: a console buffer may be far wider than what a person sees.
    const int width = info.srWindow.Right - info.srWindow.Left + 1;
    return width > 0 ? static_cast<std::size_t>(width) : 0;
}
#else
std::size_t columnsOf(int descriptor)
{
    winsize size;
    if (ioctl(descriptor, TIOCGWINSZ, &size) != 0 || size.ws_col == 0) {
        return 0;
    }
    return static_cast<std::size_t>(size.ws_col);
}
#endif

/**
 * @brief Reads the `COLUMNS` fallback (a shell exports it only sometimes; the terminal is asked first).
 */
std::size_t columnsFromEnvironment()
{
    const char* text = std::getenv("COLUMNS");
    if (text == nullptr || *text == '\0') {
        return 0;
    }
    char*                    end   = nullptr;
    const unsigned long      value = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0) {
        return 0;
    }
    return static_cast<std::size_t>(value);
}

} // namespace

/**
 * @brief The background reader this IO owns, plus everything it shares with its coroutine reads.
 *
 * @details
 * - std::getline blocks until a line arrives and cannot be interrupted, so it must not run on the thread that awaits a
 *   read: a command parked on user input has to stay cancellable, or Application::shutdown() cannot unblock it (see
 *   UserIO::cancelPendingInput()). The thread lives until the stream ends or the owner's destructor stops it, and it
 *   never touches the ConsoleUserIO that started it - only this state, held through a shared_ptr.
 * - The state's invariants live here: a line is buffered until a read takes it, a cancellation answers the read that
 *   is waiting and is cleared by the next one, and a process has at most one live reader on stdin.
 */
class ConsoleUserIO::StdinReader : public std::enable_shared_from_this<ConsoleUserIO::StdinReader> {
  public:
    /**
     * @brief Arms the next read and starts the background thread on first use.
     *
     * @return true when the read may wait on this reader; false when another instance already owns stdin.
     */
    bool beginWait()
    {
        const std::lock_guard lock(mutex_);
        cancelled_ = false;
        if (started_) {
            return true;
        }

        if (s_live_readers.fetch_add(1) != 0) {
            s_live_readers.fetch_sub(1);
            return false;
        }

        started_ = true;
        auto self = shared_from_this();
        std::thread([self] { self->readerLoop(); }).detach();
        return true;
    }

    /**
     * @brief Marks the waiting read as cancelled; wake() delivers the wakeup once the caller has released its own locks.
     */
    void requestCancel()
    {
        const std::lock_guard lock(mutex_);
        cancelled_ = true;
    }

    /**
     * @brief Wakes the waiting read (or leaves the flag set for the next check).
     */
    void wake()
    {
        line_ready_.set();
    }

    /**
     * @brief Tells the reader thread to exit after the line it is reading now.
     */
    void stop()
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }

    /**
     * @brief Waits for the next buffered line; std::nullopt when the read was cancelled or the stream ended.
     *
     * @return The line without its newline, or std::nullopt.
     */
    vn::async::Task<std::optional<String>> readLineAsync()
    {
        while (true) {
            // Re-arm before looking at the state, so a line arriving in between is not lost: set() sticks until
            // reset().
            line_ready_.reset();

            {
                const std::lock_guard lock(mutex_);
                if (cancelled_) {
                    co_return std::nullopt;
                }
                if (!lines_.empty()) {
                    String line = std::move(lines_.front());
                    lines_.pop_front();
                    co_return line;
                }
                if (eof_ || failed_) {
                    co_return std::nullopt;
                }
            }

            co_await line_ready_;
        }
    }

  private:
    /**
     * @brief The detached thread body: reads lines until EOF, a read error, or the owner's stop().
     */
    void readerLoop()
    {
        while (true) {
            std::string line;
            if (!std::getline(std::cin, line)) {
                deliver(std::string(), std::cin.eof(), !std::cin.eof());
                s_live_readers.fetch_sub(1);
                return;
            }

            deliver(std::move(line), false, false);

            const std::lock_guard lock(mutex_);
            if (stopping_) {
                s_live_readers.fetch_sub(1);
                return;
            }
        }
    }

    /**
     * @brief Moves the outcome of one blocking read into this state and wakes the waiting read.
     *
     * @param line   Line read without its newline; empty when at_eof or broken.
     * @param at_eof True when the stream ended.
     * @param broken True when reading failed.
     */
    void deliver(std::string line, bool at_eof, bool broken)
    {
        {
            const std::lock_guard lock(mutex_);
            if (at_eof || broken) {
                eof_    = at_eof;
                failed_ = broken;
            }
            else {
                lines_.push_back(String::fromUtf8(line));
            }
        }
        line_ready_.set();
    }

    std::mutex                          mutex_;         ///< Guards every field below except line_ready_.
    std::deque<String>                  lines_;         ///< Lines typed while nothing waited.
    bool                                started_{ false };    ///< Guards against a second thread.
    bool                                stopping_{ false };   ///< Set by the destructor: exit after the current line.
    bool                                eof_{ false };        ///< The stream ended.
    bool                                failed_{ false };     ///< Reading the stream failed.
    bool                                cancelled_{ false };  ///< The waiting read was cancelled.
    vn::async::AsyncManualResetEvent    line_ready_;           ///< A line arrived, or the stream ended.
};

ConsoleUserIO::ConsoleUserIO()
  : reader_(std::make_shared<StdinReader>())
  , progress_(new ConsoleProgressReporter([this](const String& line) { writeProgressLine(line); }))
{
    progress_->start();
}

ConsoleUserIO::~ConsoleUserIO()
{
    // A read parked on the shared state keeps its awaiter in a coroutine frame, so the wait state has
    // to be released before it dies (see UserIO::cancelPendingInput). Closing first makes a read that
    // the cancellation resumes come back empty instead of parking again, and the cancellation itself
    // releases the one that is waiting.
    {
        std::lock_guard state_lock(state_mutex_);
        closed_ = true;
    }

    cancelPendingInput();

    {
        std::lock_guard state_lock(state_mutex_);
        if (slot_busy_) {
            VN_LOGW("ConsoleUserIO destroyed while a user-input read was still pending: drain the command first");
        }
    }

    // Nothing to join: the thread may sit in a blocking read until the process ends. It stops after the
    // next line - at once when it is between lines - and it never touches this object, only the state it
    // shares with us.
    reader_->stop();
}

void ConsoleUserIO::putString(const String& str)
{
    writeLine(str);
}

void ConsoleUserIO::writeLine(const String& str)
{
    if (!result_enabled_.load(std::memory_order_relaxed)) {
        return;
    }

    // The stream is shared: a command writes from whatever thread it resumed on.
    std::lock_guard lock(output_mutex_);
    std::cout << str.as_std_str() << std::endl;
}

void ConsoleUserIO::writeProgressLine(const String& str)
{
    if (!progress_enabled_.load(std::memory_order_relaxed)) {
        return;
    }

    // A progress line is a diagnostic, not the command's result: the CLI keeps it on stderr so stdout stays parseable.
    std::lock_guard lock(output_mutex_);
    std::ostream&     stream = progress_to_stderr_.load(std::memory_order_relaxed) ? std::cerr : std::cout;
    stream << str.as_std_str() << std::endl;
}

void ConsoleUserIO::setNonInteractive(bool non_interactive)
{
    non_interactive_.store(non_interactive, std::memory_order_relaxed);
}

void ConsoleUserIO::setProgressToStderr(bool to_stderr)
{
    progress_to_stderr_.store(to_stderr, std::memory_order_relaxed);
}

void ConsoleUserIO::setProgressEnabled(bool enabled)
{
    progress_enabled_.store(enabled, std::memory_order_relaxed);
}

void ConsoleUserIO::setResultEnabled(bool enabled)
{
    result_enabled_.store(enabled, std::memory_order_relaxed);
}

void ConsoleUserIO::clear()
{
    if (!result_enabled_.load(std::memory_order_relaxed)) {
        return;
    }

    std::lock_guard lock(output_mutex_);
    // ANSI: clear the screen and move the cursor home.
    std::cout << "\033[2J\033[1;1H" << std::flush;
}

bool ConsoleUserIO::isInteractive() const
{
    if (non_interactive_.load(std::memory_order_relaxed)) {
        return false;
    }
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

std::size_t ConsoleUserIO::terminalColumns() const
{
#if defined(_WIN32)
    if (const std::size_t width = columnsOf(STD_OUTPUT_HANDLE)) {
        return width;
    }
    if (const std::size_t width = columnsOf(STD_ERROR_HANDLE)) {
        return width;
    }
#else
    if (const std::size_t width = columnsOf(STDOUT_FILENO)) {
        return width;
    }
    if (const std::size_t width = columnsOf(STDERR_FILENO)) {
        return width;
    }
#endif
    if (const std::size_t width = columnsFromEnvironment()) {
        return width;
    }
    return detail::kDefaultTextColumns;
}

bool ConsoleUserIO::hasPendingInput() const
{
    std::lock_guard state_lock(state_mutex_);
    return slot_busy_;
}

void ConsoleUserIO::cancelPendingInput()
{
    bool waiting = false;
    {
        const std::lock_guard state_lock(state_mutex_);
        waiting = slot_busy_;
        if (waiting) {
            reader_->requestCancel();
        }
    }

    if (waiting) {
        // Outside both locks: set() resumes the awaiting read on this thread, and
        // that read takes state_mutex_ again to release the slot. A line that is
        // already typed stays buffered for the next read.
        reader_->wake();
    }
}

bool ConsoleUserIO::beginRead()
{
    const std::lock_guard state_lock(state_mutex_);
    if (closed_) {
        VN_LOGW("A user-input read was started while the headless I/O is shutting down; refusing it");
        return false;
    }
    if (non_interactive_.load(std::memory_order_relaxed)) {
        // The host declared that no person can answer (a pipe, a batch run, --non-interactive): refuse instead of
        // parking a command on stdin where nothing will ever wake it.
        VN_LOGW("A user-input read was requested on a non-interactive host; refusing it");
        return false;
    }
    if (slot_busy_) {
        VN_LOGW("A user-input read is already waiting; refusing the new one");
        return false;
    }
    if (!reader_->beginWait()) {
        VN_LOGE("stdin already has a reader (another ConsoleUserIO); refusing this read");
        return false;
    }

    slot_busy_ = true;
    return true;
}

void ConsoleUserIO::endRead() noexcept
{
    std::lock_guard state_lock(state_mutex_);
    slot_busy_ = false;
}

vn::async::Task<std::optional<String>> ConsoleUserIO::readLineAsync(const String& prompt)
{
    if (!beginRead()) {
        co_return std::nullopt;
    }
    const ReadScope scope{ this }; // frees the interaction slot however this ends

    if (!prompt.empty()) {
        putString(prompt);
    }

    // Hold the reader through the await so it outlives this object if the destructor resumes this read first.
    auto reader = reader_;
    co_return co_await reader->readLineAsync();
}

vn::async::Task<std::optional<String>> ConsoleUserIO::promptLine(const String& prompt,
                                                                 const std::vector<String>& extensions, bool multiple)
{
    const String requirements = requirementSummary(extensions, multiple);
    co_return co_await readLineAsync(promptWithRequirements(prompt, requirements));
}

vn::async::Task<std::optional<String>> ConsoleUserIO::askStringAsync(const String& prompt)
{
    co_return co_await readLineAsync(prompt);
}

vn::async::Task<std::optional<int>> ConsoleUserIO::askIntAsync(const String& prompt)
{
    const auto line = co_await readLineAsync(prompt);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    int value = 0;
    co_return parseInt(*line, value) ? std::optional<int>(value) : std::nullopt;
}

vn::async::Task<std::optional<double>> ConsoleUserIO::askDoubleAsync(const String& prompt)
{
    const auto line = co_await readLineAsync(prompt);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    double value = 0.0;
    co_return parseDouble(*line, value) ? std::optional<double>(value) : std::nullopt;
}

vn::async::Task<std::optional<math::Point3d>> ConsoleUserIO::askPoint3dAsync(const String& prompt)
{
    const auto line = co_await readLineAsync(prompt);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    math::Point3d point;
    co_return parsePoint3d(*line, point) ? std::optional<math::Point3d>(point) : std::nullopt;
}

vn::async::Task<std::optional<std::filesystem::path>> ConsoleUserIO::askFileAsync(const String& prompt, const FileReadOptions& options)
{
    const std::vector<String> accepted = acceptedExtensions(options.filters, options.extensions);
    const auto                line     = co_await promptLine(prompt, accepted, /*multiple=*/false);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    const PathCheckResult check = checkPath(*line, options);
    if (!check.path) {
        // The headless side does not re-prompt (that would ask a person to retype): print the reason and end the read.
        putString(check.message);
        co_return std::nullopt;
    }
    co_return *check.path;
}

vn::async::Task<std::optional<UserIO::PathList>> ConsoleUserIO::askFilesAsync(const String& prompt, const FileReadOptions& options)
{
    const std::vector<String> accepted = acceptedExtensions(options.filters, options.extensions);
    const auto                line     = co_await promptLine(prompt, accepted, /*multiple=*/true);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    const PathLineCheckResult check = checkPathLine(*line, options);
    if (!check.paths) {
        putString(check.message);
        co_return std::nullopt;
    }
    co_return *check.paths;
}

vn::async::Task<std::optional<std::filesystem::path>> ConsoleUserIO::askDirectoryAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const auto line = co_await promptLine(prompt, {}, /*multiple=*/false);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    const PathCheckResult check = checkPath(*line, options);
    if (!check.path) {
        putString(check.message);
        co_return std::nullopt;
    }
    co_return *check.path;
}

vn::async::Task<std::optional<UserIO::PathList>> ConsoleUserIO::askDirectoriesAsync(const String& prompt, const DirectoryReadOptions& options)
{
    const auto line = co_await promptLine(prompt, {}, /*multiple=*/true);
    if (!line.has_value()) {
        co_return std::nullopt;
    }

    const PathLineCheckResult check = checkPathLine(*line, options);
    if (!check.paths) {
        putString(check.message);
        co_return std::nullopt;
    }
    co_return *check.paths;
}

VN_APPFW_NS_END

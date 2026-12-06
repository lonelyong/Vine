#include "CliStopWatcher.hpp"

#include <utility>

#include <vine/logging/Log.hpp>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>

#    include <QWinEventNotifier>
#else
#    include <csignal>
#    include <fcntl.h>
#    include <unistd.h>

#    include <QSocketNotifier>
#endif

VN_APPFW_NS_BEGIN

namespace
{

/// The signal number the callback reports for Ctrl-C / Ctrl-Break on Windows; the same numbers POSIX uses.
constexpr int kInterruptSignal = 2;  // SIGINT
constexpr int kTerminateSignal = 15; // SIGTERM

/// Upper bound on how many coalesced requests are replayed in one wakeup: a signal storm is one request per user.
constexpr int kMaxReplayedRequests = 8;

#if defined(_WIN32)

/// The event a console control request sets. Process-wide and never closed: a handler that was already running must not
/// touch a closed handle, and one console process installs one watcher at a time.
HANDLE s_ctrl_event = nullptr;

/// Requests that arrived since the last wakeup, and the last one's signal number.
volatile LONG s_pending_requests = 0;
volatile LONG s_last_signal      = 0;

/**
 * @brief Console control handler: counts the request and wakes the application thread, and nothing else.
 *
 * @details
 * - Runs on a thread the system creates, not in signal context, but it still does the least possible work.
 * - Returns FALSE for the close/logoff/shutdown events, so those keep their default handling.
 *
 * @param type The control event being delivered.
 * @return TRUE when the event was consumed.
 */
BOOL WINAPI cliConsoleCtrlHandler(DWORD type)
{
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) {
        return FALSE;
    }
    ::InterlockedExchange(&s_last_signal, type == CTRL_BREAK_EVENT ? kTerminateSignal : kInterruptSignal);
    ::InterlockedIncrement(&s_pending_requests);
    if (s_ctrl_event != nullptr) {
        ::SetEvent(s_ctrl_event);
    }
    return TRUE;
}

#else

/// Self-pipe the signal handlers write to. Process-wide and never closed (see the Windows note above).
int s_signal_pipe_read  = -1;
int s_signal_pipe_write = -1;

/// Requests that arrived since the last wakeup, and the last one's signal number.
volatile std::sig_atomic_t s_pending_requests = 0;
volatile std::sig_atomic_t s_last_signal      = 0;

/**
 * @brief SIGINT / SIGTERM handler: one async-signal-safe write, no allocation and no locks.
 *
 * @param signal_number The delivered signal.
 */
extern "C" void cliStopHandler(int signal_number)
{
    s_last_signal = signal_number;
    // Saturating: a storm of requests needs no more than the replay bound below, and the counter must stay exact
    // enough for "there was more than one".
    if (s_pending_requests < kMaxReplayedRequests) {
        s_pending_requests = s_pending_requests + 1;
    }
    if (s_signal_pipe_write < 0) {
        return;
    }

    const char wakeup = 1;
    // A full pipe means a wakeup is already pending, which is all the application thread needs.
    static_cast<void>(::write(s_signal_pipe_write, &wakeup, 1));
}

/**
 * @brief Creates the process-wide self-pipe once; both ends are non-blocking.
 *
 * @return true when the pipe exists and is usable.
 */
bool ensureSignalPipe()
{
    if (s_signal_pipe_read >= 0) {
        return true;
    }

    int fds[2] = { -1, -1 };
    if (::pipe(fds) != 0) {
        return false;
    }
    for (const int fd : fds) {
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
            ::close(fds[0]);
            ::close(fds[1]);
            return false;
        }
    }

    s_signal_pipe_read  = fds[0];
    s_signal_pipe_write = fds[1];
    return true;
}

/**
 * @brief Reads everything the pipe holds; returns after the first would-block.
 */
void drainSignalPipe()
{
    char buffer[64];
    while (::read(s_signal_pipe_read, buffer, sizeof buffer) > 0) {
        static_cast<void>(buffer);
    }
}

#endif

} // namespace

/**
 * @brief Platform state: the notifier that delivers the wakeup and what must be restored on destruction.
 */
struct CliStopWatcher::Impl
{
    explicit Impl(std::function<void(int)> callback)
      : on_stop(std::move(callback))
    {
#if defined(_WIN32)
        if (s_ctrl_event == nullptr) {
            s_ctrl_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        if (s_ctrl_event != nullptr) {
            notifier = std::make_unique<QWinEventNotifier>(s_ctrl_event);
            QObject::connect(notifier.get(), &QWinEventNotifier::activated, notifier.get(), [this](HANDLE) {
                // Reset first: a request that arrives next must produce a fresh activation, not a spin on a set event.
                ::ResetEvent(s_ctrl_event);
                const int pending = static_cast<int>(::InterlockedExchange(&s_pending_requests, 0));
                const int signal  = static_cast<int>(::InterlockedCompareExchange(&s_last_signal, 0, 0));
                deliver(pending, signal);
            });
            installed = ::SetConsoleCtrlHandler(&cliConsoleCtrlHandler, TRUE) != 0;
        }
#else
        if (ensureSignalPipe()) {
            // A byte left by a previous watcher would look like a fresh signal: drop it before this watcher owns one.
            drainSignalPipe();
            s_pending_requests = 0;
            previous_int       = std::signal(SIGINT, &cliStopHandler);
            previous_term      = std::signal(SIGTERM, &cliStopHandler);
            installed          = previous_int != SIG_ERR && previous_term != SIG_ERR;
            if (installed) {
                notifier = std::make_unique<QSocketNotifier>(s_signal_pipe_read, QSocketNotifier::Read);
                QObject::connect(notifier.get(), &QSocketNotifier::activated, notifier.get(), [this](QSocketDescriptor, QSocketNotifier::Type) {
                    drainSignalPipe();
                    const int pending = static_cast<int>(s_pending_requests);
                    s_pending_requests = 0;
                    deliver(pending, static_cast<int>(s_last_signal));
                });
            }
        }
#endif

        if (!installed) {
            VN_LOGW("Stop-request handling could not be installed; the process keeps its previous signal behaviour");
        }
    }

    ~Impl()
    {
#if defined(_WIN32)
        if (installed) {
            ::SetConsoleCtrlHandler(&cliConsoleCtrlHandler, FALSE);
        }
#else
        if (installed) {
            std::signal(SIGINT, previous_int);
            std::signal(SIGTERM, previous_term);
        }
#endif
        // Removed before the notifier: after the handlers are restored nothing writes the wakeup this notifier drains.
        notifier.reset();
    }

    /**
     * @brief Runs the callback once per replayed request.
     *
     * @param pending Requests that arrived since the last wakeup.
     * @param signal  Signal number of the last one.
     */
    void deliver(int pending, int signal)
    {
        if (pending <= 0) {
            return;
        }
        const int replay = pending < kMaxReplayedRequests ? pending : kMaxReplayedRequests;
        for (int index = 0; index < replay; ++index) {
            on_stop(signal);
        }
    }

    /// Callback run on the application thread, with the signal number.
    std::function<void(int)> on_stop;

    /// Whether the platform handlers/notifier are installed.
    bool installed = false;

#if defined(_WIN32)
    /// Delivers the console-control event on the application thread.
    std::unique_ptr<QWinEventNotifier> notifier;
#else
    /// Delivers the self-pipe byte on the application thread.
    std::unique_ptr<QSocketNotifier> notifier;

    /// SIGINT disposition this watcher replaced.
    void (*previous_int)(int) = SIG_DFL;

    /// SIGTERM disposition this watcher replaced.
    void (*previous_term)(int) = SIG_DFL;
#endif
};

CliStopWatcher::CliStopWatcher(std::function<void(int)> on_stop)
  : impl(std::make_unique<Impl>(std::move(on_stop)))
{}

CliStopWatcher::~CliStopWatcher() = default;

VN_APPFW_NS_END

#include "CliSigintWatcher.hpp"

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

#if defined(_WIN32)

namespace
{

/// The event a Ctrl-C sets. Process-wide and never closed: a handler that was already running must not touch a closed
/// handle, and one console process installs one watcher at a time.
HANDLE s_ctrl_event = nullptr;

/**
 * @brief Console control handler: wakes the application thread, and nothing else.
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
    if (s_ctrl_event != nullptr) {
        ::SetEvent(s_ctrl_event);
    }
    return TRUE;
}

} // namespace

#else

namespace
{

/// Self-pipe the signal handler writes to. Process-wide and never closed (see the Windows note above).
int s_signal_pipe_read  = -1;
int s_signal_pipe_write = -1;

/**
 * @brief SIGINT handler: one async-signal-safe write, no allocation and no locks.
 *
 * @param signal_number The delivered signal; always SIGINT here.
 */
extern "C" void cliSigintHandler(int signal_number)
{
    static_cast<void>(signal_number);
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
    while (::read(s_signal_pipe_read, buffer, sizeof buffer) > 0) {}
}

} // namespace

#endif

/**
 * @brief Platform state: the notifier that delivers the wakeup and what must be restored on destruction.
 */
struct CliSigintWatcher::Impl
{
    explicit Impl(std::function<void()> callback)
      : on_sigint(std::move(callback))
    {
#if defined(_WIN32)
        if (s_ctrl_event == nullptr) {
            s_ctrl_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        if (s_ctrl_event != nullptr) {
            notifier = std::make_unique<QWinEventNotifier>(s_ctrl_event);
            QObject::connect(notifier.get(), &QWinEventNotifier::activated, notifier.get(), [this](HANDLE) {
                // Reset first: a second Ctrl-C must produce at most one more activation, not a spin on a set event.
                ::ResetEvent(s_ctrl_event);
                deliver();
            });
            installed = ::SetConsoleCtrlHandler(&cliConsoleCtrlHandler, TRUE) != 0;
        }
#else
        if (ensureSignalPipe()) {
            // A byte left by a previous watcher would look like a fresh signal: drop it before this watcher owns one.
            drainSignalPipe();
            previous  = std::signal(SIGINT, &cliSigintHandler);
            installed = previous != SIG_ERR;
            if (installed) {
                notifier = std::make_unique<QSocketNotifier>(s_signal_pipe_read, QSocketNotifier::Read);
                QObject::connect(
                    notifier.get(), &QSocketNotifier::activated, notifier.get(),
                    [this](QSocketDescriptor, QSocketNotifier::Type) {
                        drainSignalPipe();
                        deliver();
                    });
            }
        }
#endif

        if (!installed) {
            VN_LOGW("Ctrl-C handling could not be installed; the process keeps its previous SIGINT behaviour");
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
            std::signal(SIGINT, previous);
        }
#endif
        // Removed before the notifier: after the handler is restored nothing writes the wakeup this notifier drains.
        notifier.reset();
    }

    /**
     * @brief Runs the callback once; later wakeups are drained but change nothing.
     */
    void deliver()
    {
        if (delivered) {
            return;
        }
        delivered = true;
        on_sigint();
    }

    /// Callback run on the application thread.
    std::function<void()> on_sigint;

#if defined(_WIN32)
    /// Delivers the console-control event on the application thread.
    std::unique_ptr<QWinEventNotifier> notifier;
#else
    /// Delivers the self-pipe byte on the application thread.
    std::unique_ptr<QSocketNotifier> notifier;

    /// SIGINT disposition this watcher replaced.
    void (*previous)(int) = SIG_DFL;
#endif

    /// Whether the platform handler/notifier pair was installed.
    bool installed = false;

    /// Whether the callback already ran.
    bool delivered = false;
};

CliSigintWatcher::CliSigintWatcher(std::function<void()> on_sigint)
  : impl(std::make_unique<Impl>(std::move(on_sigint)))
{}

CliSigintWatcher::~CliSigintWatcher() = default;

VN_APPFW_NS_END

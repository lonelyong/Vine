#include "CliSignalSource.hpp"

#include <cerrno>
#include <csignal>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#else
#    include <fcntl.h>
#    include <unistd.h>
#endif

VN_APPFW_NS_BEGIN

namespace
{

/// Upper bound on how many coalesced requests are replayed in one wakeup: a signal storm is one request per user.
constexpr int kMaxReplayedRequests = 8;

#if defined(_WIN32)

/// The event a console control request sets. Process-wide and never closed: a handler that was already running must not
/// touch a closed handle, and one console process installs one source at a time.
HANDLE s_ctrl_event = nullptr;

/// Requests that arrived since the last wakeup, and the last one's signal number.
volatile LONG s_pending_requests = 0;
volatile LONG s_last_signal      = 0;

/**
 * @brief Console control handler: records the request and wakes the consumer, and nothing else.
 *
 * @param type The control event being delivered.
 * @return TRUE when the event was consumed.
 */
BOOL WINAPI cliSignalCtrlHandler(DWORD type)
{
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) {
        return FALSE;
    }
    ::InterlockedExchange(&s_last_signal, type == CTRL_BREAK_EVENT ? 15 : 2);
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

/// Write side currently owned by the active source; -1 when no source is installed.
volatile std::sig_atomic_t s_active_pipe_write = -1;

/// Record bytes written into the self-pipe: one record per delivered signal, plus a zero byte for wake().
constexpr char kSignalRecordWake     = 0;
constexpr char kSignalRecordInt      = 1;
constexpr char kSignalRecordTerminate = 2;

/**
 * @brief SIGINT / SIGTERM handler: one async-signal-safe record write, no allocation and no locks.
 *
 * @details
 * - The signal number travels in the record byte itself; the consumer counts records, so no shared counter crosses
 *   the handler/consumer thread boundary and a request arriving during a drain cannot be lost.
 * - `errno` is saved and restored: a non-blocking write may fail with `EAGAIN` when the pipe is full, and a signal
 *   handler must not change the interrupted thread's error state.
 *
 * @param signal_number The delivered signal.
 */
extern "C" void cliSignalHandler(int signal_number)
{
    const int saved_errno = errno;
    const int fd          = static_cast<int>(s_active_pipe_write);
    if (fd >= 0) {
        const char record = signal_number == SIGTERM ? kSignalRecordTerminate : kSignalRecordInt;
        // A full pipe already has a wakeup pending; the consumer drains every record that was written.
        static_cast<void>(::write(fd, &record, 1));
    }
    errno = saved_errno;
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
 * @brief Reads every record the pipe holds, counts signal records and keeps the last signal number.
 *
 * @param signal_number Receives the last signal number seen, or 0 when no signal record was drained.
 * @return Number of signal records drained (zero-byte wake records are ignored).
 */
int consumeSignalRecords(int& signal_number) noexcept
{
    signal_number = 0;
    if (s_signal_pipe_read < 0) {
        return 0;
    }

    int         pending = 0;
    char        buffer[64];
    while (true) {
        const ssize_t got = ::read(s_signal_pipe_read, buffer, sizeof buffer);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            break;
        }
        for (ssize_t index = 0; index < got; ++index) {
            if (buffer[index] == kSignalRecordInt) {
                ++pending;
                signal_number = SIGINT;
            }
            else if (buffer[index] == kSignalRecordTerminate) {
                ++pending;
                signal_number = SIGTERM;
            }
        }
    }
    return pending;
}

#endif

} // namespace

struct CliSignalSource::Impl
{
    bool installed = false;

#if defined(_WIN32)
    // Windows uses the process-wide event and handler only; no previous handler handle is exposed by the API.
#else
    void (*previous_int)(int)  = SIG_DFL;
    void (*previous_term)(int) = SIG_DFL;
#endif

    Impl()
    {
#if defined(_WIN32)
        if (s_ctrl_event == nullptr) {
            s_ctrl_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        if (s_ctrl_event == nullptr) {
            return;
        }
        ::ResetEvent(s_ctrl_event);
        s_pending_requests = 0;
        s_last_signal      = 0;
        installed          = ::SetConsoleCtrlHandler(&cliSignalCtrlHandler, TRUE) != 0;
        if (!installed) {
            return;
        }
#else
        if (!ensureSignalPipe()) {
            return;
        }
        // A record left by a previous source would look like a fresh signal: drop it before this source owns the pipe.
        int stale_signal = 0;
        static_cast<void>(consumeSignalRecords(stale_signal));
        s_active_pipe_write = s_signal_pipe_write;
        previous_int        = std::signal(SIGINT, &cliSignalHandler);
        previous_term       = std::signal(SIGTERM, &cliSignalHandler);
        installed           = previous_int != SIG_ERR && previous_term != SIG_ERR;
        if (!installed) {
            if (previous_int != SIG_ERR) {
                std::signal(SIGINT, previous_int);
            }
            if (previous_term != SIG_ERR) {
                std::signal(SIGTERM, previous_term);
            }
            s_active_pipe_write = -1;
            return;
        }
#endif
    }

    ~Impl()
    {
        if (!installed) {
            return;
        }
#if defined(_WIN32)
        ::SetConsoleCtrlHandler(&cliSignalCtrlHandler, FALSE);
#else
        // Restore the dispositions before withdrawing the write side: a handler that was already running must finish
        // writing through the still-valid process-wide pipe.
        std::signal(SIGINT, previous_int);
        std::signal(SIGTERM, previous_term);
        s_active_pipe_write = -1;
#endif
    }
};

CliSignalSource::CliSignalSource()
  : impl(std::make_unique<Impl>())
{}

CliSignalSource::~CliSignalSource() = default;

bool CliSignalSource::isInstalled() const noexcept
{
    return impl != nullptr && impl->installed;
}

#if defined(_WIN32)

void* CliSignalSource::waitHandle() const noexcept
{
    return isInstalled() ? s_ctrl_event : nullptr;
}

#else

int CliSignalSource::readDescriptor() const noexcept
{
    return isInstalled() ? s_signal_pipe_read : -1;
}

#endif

int CliSignalSource::takePending(int& signal_number) noexcept
{
    signal_number = 0;
    if (!isInstalled()) {
        return 0;
    }
#if defined(_WIN32)
    // Reset first: a request that arrives next must produce a fresh activation, not a spin on a set event.
    ::ResetEvent(s_ctrl_event);
    const int pending = static_cast<int>(::InterlockedExchange(&s_pending_requests, 0));
    if (pending <= 0) {
        return 0;
    }
    signal_number = static_cast<int>(::InterlockedCompareExchange(&s_last_signal, 0, 0));
    return pending > kMaxReplayedRequests ? kMaxReplayedRequests : pending;
#else
    const int pending = consumeSignalRecords(signal_number);
    return pending > kMaxReplayedRequests ? kMaxReplayedRequests : pending;
#endif
}

void CliSignalSource::wake() noexcept
{
    if (!isInstalled()) {
        return;
    }
#if defined(_WIN32)
    ::SetEvent(s_ctrl_event);
#else
    const char wakeup = kSignalRecordWake;
    static_cast<void>(::write(s_signal_pipe_write, &wakeup, 1));
#endif
}


VN_APPFW_NS_END

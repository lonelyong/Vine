#pragma once

#include <cstdint>
#include <memory>

#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Process-level SIGINT/SIGTERM source shared by the host and pre-host CLI watchers.
 *
 * @details
 * - Installs the platform signal handlers once for its lifetime: on POSIX a handler writes one signal-record byte per
 *   delivered signal to a process-wide self-pipe and the consumer counts the drained records; on Windows a console
 *   control handler records the request atomically and sets a manual-reset event. The handler itself performs only
 *   async-signal-safe work, and no shared counter crosses a handler/consumer thread boundary.
 * - A consumer (the host's Qt notifier or the action watcher's thread) waits on the source's platform wait handle and
 *   calls takePending() to drain the wakeup and collect the coalesced requests. This class owns no event loop, so the
 *   same source serves both a Qt-driven host and a pre-host synchronous action.
 * - One source is active per process at a time: the CLI has one live host or one running pre-host action, never both.
 *   The destructor restores the previous signal dispositions; the pipe/event is process-wide and never closed, so a
 *   handler already running cannot write into a closed descriptor.
 *
 * @warning The class is framework-private and must be used on/for the process whose signal handlers it installs; it
 *          does not create threads or an event loop.
 */
class CliSignalSource
{
  public:
    /// Installs the platform signal handlers and prepares the process-wide wait primitive.
    CliSignalSource();

    /// Restores the previous signal dispositions.
    ~CliSignalSource();

    CliSignalSource(const CliSignalSource&) = delete;
    CliSignalSource& operator=(const CliSignalSource&) = delete;
    CliSignalSource(CliSignalSource&&) = delete;
    CliSignalSource& operator=(CliSignalSource&&) = delete;

  public:
    /**
     * @brief Reports whether the platform handlers and wait primitive were installed.
     *
     * @return true when the source can deliver stop requests.
     */
    bool isInstalled() const noexcept;

#if defined(_WIN32)
    /**
     * @brief Returns the manual-reset event the console handler sets.
     *
     * @return The event handle as an opaque pointer, or nullptr when not installed.
     */
    void* waitHandle() const noexcept;
#else
    /**
     * @brief Returns the self-pipe read descriptor to poll for a pending request.
     *
     * @return The read descriptor, or -1 when not installed.
     */
    int readDescriptor() const noexcept;
#endif

    /**
     * @brief Drains the platform wakeup and takes the coalesced requests.
     *
     * @details
     * - Resets the event on Windows or drains the pipe on POSIX, and clears the pending counter. The returned count is
     *   clamped to the source's replay bound; @p signal_number receives the last delivered signal number (POSIX
     *   SIGINT/SIGTERM; Windows CTRL_C reports SIGINT and CTRL_BREAK reports SIGTERM).
     * - Safe to call from the consumer thread; the handler only writes to the wakeup/event and updates async-signal-safe
     *   counters.
     *
     * @param signal_number Receives the last signal number when a request was pending.
     * @return Number of coalesced requests taken, or 0 when none was pending.
     */
    int takePending(int& signal_number) noexcept;

    /**
     * @brief Wakes the source's wait primitive without recording a signal request.
     *
     * @details Used by a watcher thread to leave its poll/wait promptly when its owner stops; the wake carries no
     * signal number and adds no request to takePending().
     */
    void wake() noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_APPFW_NS_END

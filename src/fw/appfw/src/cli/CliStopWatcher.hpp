#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <functional>
#include <memory>

VN_APPFW_NS_BEGIN

/**
 * @brief Delivers a stop request (SIGINT / SIGTERM) to the application thread as one callback per request.
 *
 * @details
 * - A signal handler may only do async-signal-safe work: it records the signal number and writes one byte to a
 *   process-wide self-pipe (POSIX) or sets a manual-reset event (Windows console control handler). A
 *   `QSocketNotifier` / `QWinEventNotifier` owned by this object wakes the application thread and runs the callback
 *   there, where cancelling command chains and calling `Application::exit()` are legal.
 * - EVERY request is delivered, not only the first: the first one may be answered by "let the work finish"
 *   (`QuitPolicy::WaitForWork`), and the second is what escalates to "stop it now". Requests that arrive before the
 *   event loop wakes are counted and delivered in order.
 * - The watcher installs while it exists and restores the previous dispositions in its destructor. The pipe/event is
 *   process-wide and deliberately never closed, so a handler that was already running cannot write into a closed
 *   descriptor; it also cannot outlive the object that drains it, because the handlers are removed first.
 * - One watcher per process at a time: the CLI has one live Application, and a second watcher would replace the first
 *   one's signal dispositions while both drain the same pipe.
 *
 * @warning The callback runs on the application thread while the event loop is running; it must not block and must not
 * destroy this object.
 */
class CliStopWatcher
{
  public:
    /**
     * @brief Installs the SIGINT and SIGTERM handlers and starts watching for them.
     *
     * @details
     * - Must be constructed on the application thread after the `QCoreApplication` exists: the notifier registers with
     *   the event dispatcher.
     * - On Windows only the console control handler exists: `CTRL_C_EVENT` is reported as `SIGINT` (2) and
     *   `CTRL_BREAK_EVENT` as `SIGTERM` (15), so the callback sees one vocabulary on both platforms.
     * - A platform failure (no pipe, no event, handler refused) is logged and leaves the previous actions in place; a
     *   console process then behaves like any other program on Ctrl-C.
     *
     * @param on_stop Callback to run on the application thread, with the signal number that arrived.
     */
    explicit CliStopWatcher(std::function<void(int)> on_stop);

    /**
     * @brief Removes the handlers, stops the notifier and restores the previous dispositions.
     */
    ~CliStopWatcher();

    CliStopWatcher(const CliStopWatcher&) = delete;
    CliStopWatcher& operator=(const CliStopWatcher&) = delete;
    CliStopWatcher(CliStopWatcher&&) = delete;
    CliStopWatcher& operator=(CliStopWatcher&&) = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_APPFW_NS_END

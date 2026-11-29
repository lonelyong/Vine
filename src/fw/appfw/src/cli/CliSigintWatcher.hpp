#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <functional>
#include <memory>

VN_APPFW_NS_BEGIN

/**
 * @brief Delivers Ctrl-C to the application thread as one callback.
 *
 * @details
 * - A signal handler may only do async-signal-safe work: it writes one byte to a process-wide self-pipe (POSIX) or sets
 *   a manual-reset event (Windows console control handler). A `QSocketNotifier` / `QWinEventNotifier` owned by this
 *   object wakes the application thread and runs the callback there, where cancelling command chains and calling
 *   `Application::exit()` are legal.
 * - The callback runs at most once. Signals that arrive after the first one are drained and change nothing: a Ctrl-C
 *   that is already being handled does not need a second answer.
 * - The watcher installs while it exists and restores the previous disposition in its destructor. The pipe/event is
 *   process-wide and deliberately never closed, so a handler that was already running cannot write into a closed
 *   descriptor; it also cannot outlive the object that drains it, because the handler is removed first.
 * - One watcher per process at a time: the CLI has one live Application, and a second watcher would replace the first
 *   one's signal disposition while both drain the same pipe.
 *
 * @warning The callback runs on the application thread while the event loop is running; it must not block and must not
 * destroy this object.
 */
class CliSigintWatcher
{
  public:
    /**
     * @brief Installs the SIGINT handler and starts watching for it.
     *
     * @details
     * - Must be constructed on the application thread after the `QCoreApplication` exists: the notifier registers with
     *   the event dispatcher.
     * - A platform failure (no pipe, no event, handler refused) is logged and leaves the previous SIGINT action in
     *   place; a console process then behaves like any other program on Ctrl-C.
     *
     * @param on_sigint Callback to run once on the application thread.
     */
    explicit CliSigintWatcher(std::function<void()> on_sigint);

    /**
     * @brief Removes the handler, stops the notifier and restores the previous SIGINT disposition.
     */
    ~CliSigintWatcher();

    CliSigintWatcher(const CliSigintWatcher&) = delete;
    CliSigintWatcher& operator=(const CliSigintWatcher&) = delete;
    CliSigintWatcher(CliSigintWatcher&&) = delete;
    CliSigintWatcher& operator=(CliSigintWatcher&&) = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_APPFW_NS_END

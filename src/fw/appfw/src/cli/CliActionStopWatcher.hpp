#pragma once

#include <functional>
#include <memory>

#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Delivers pre-host stop requests (SIGINT / SIGTERM) on a watcher thread, without a Qt event loop.
 *
 * @details
 * - Used while a standalone CLI action runs before an Application exists. It shares the process signal source with
 *   the host watcher, but waits on the platform primitive from a thread instead of a Qt notifier, so an action that
 *   runs synchronously on the main thread can still observe a cooperative stop request.
 * - The callback runs on the watcher thread once per coalesced request, with the signal number. It must only perform
 *   thread-safe work (for example requesting a stop source); it must not call Qt or destroy this watcher.
 * - The destructor stops and joins the watcher thread before restoring the signal dispositions. One watcher is active
 *   at a time, and a pre-host watcher is destroyed before the host's watcher is created.
 */
class CliActionStopWatcher
{
  public:
    /**
     * @brief Installs the process signal source and starts the watcher thread.
     *
     * @param on_stop Callback run on the watcher thread for each replayed request.
     */
    explicit CliActionStopWatcher(std::function<void(int)> on_stop);

    /**
     * @brief Stops the thread, joins it and restores the signal dispositions.
     */
    ~CliActionStopWatcher();

    CliActionStopWatcher(const CliActionStopWatcher&)            = delete;
    CliActionStopWatcher& operator=(const CliActionStopWatcher&) = delete;
    CliActionStopWatcher(CliActionStopWatcher&&)                 = delete;
    CliActionStopWatcher& operator=(CliActionStopWatcher&&)      = delete;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

VN_APPFW_NS_END

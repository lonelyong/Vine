#include "CliActionStopWatcher.hpp"

#include <atomic>
#include <cerrno>
#include <thread>
#include <utility>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#else
#    include <poll.h>
#endif

#include <vine/logging/Log.hpp>

#include "CliSignalSource.hpp"

VN_APPFW_NS_BEGIN

struct CliActionStopWatcher::Impl
{
    explicit Impl(std::function<void(int)> callback)
      : on_stop(std::move(callback))
      , source()
    {
        if (!source.isInstalled() || !on_stop) {
            return;
        }
        thread = std::thread([this] { loop(); });
    }

    ~Impl()
    {
        stopping.store(true, std::memory_order_release);
        if (thread.joinable()) {
            source.wake();
            thread.join();
        }
    }

    /**
     * @brief Waits for the platform wakeup, drains it and replays each request to the callback.
     */
    void loop()
    {
        while (!stopping.load(std::memory_order_acquire)) {
#if defined(_WIN32)
            const HANDLE event = static_cast<HANDLE>(source.waitHandle());
            const DWORD  woke  = ::WaitForSingleObject(event, INFINITE);
            if (woke == WAIT_OBJECT_0) {
                int       signal  = 0;
                const int pending = source.takePending(signal);
                replay(pending, signal);
            }
#else
            pollfd descriptor{};
            descriptor.fd     = source.readDescriptor();
            descriptor.events = POLLIN;
            const int ready   = ::poll(&descriptor, 1, -1);
            if (ready > 0 && (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
                int       signal  = 0;
                const int pending = source.takePending(signal);
                replay(pending, signal);
            }
            else if (ready < 0 && errno == EINTR) {
                continue;
            }
#endif
        }
    }

    /**
     * @brief Invokes the callback once per coalesced request.
     */
    void replay(int pending, int signal)
    {
        if (pending <= 0 || !on_stop) {
            return;
        }
        for (int index = 0; index < pending; ++index) {
            on_stop(signal);
        }
    }

    std::function<void(int)> on_stop;
    CliSignalSource          source;
    std::atomic<bool>        stopping{ false };
    std::thread              thread;
};

CliActionStopWatcher::CliActionStopWatcher(std::function<void(int)> on_stop)
  : impl(std::make_unique<Impl>(std::move(on_stop)))
{
    if (impl->source.isInstalled() && !impl->on_stop) {
        VN_LOGW("A pre-host action stop watcher was created without a callback; stop requests are not observed");
    }
}

CliActionStopWatcher::~CliActionStopWatcher() = default;

VN_APPFW_NS_END

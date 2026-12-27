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
#    include <QSocketNotifier>
#endif

#include "CliSignalSource.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief Platform state: the shared signal source and the Qt notifier that delivers its wakeup on the application thread.
 */
struct CliStopWatcher::Impl
{
    explicit Impl(std::function<void(int)> callback)
      : on_stop(std::move(callback))
      , source()
    {
        if (!source.isInstalled()) {
            VN_LOGW("Stop-request handling could not be installed; the process keeps its previous signal behaviour");
            return;
        }
#if defined(_WIN32)
        const HANDLE event = static_cast<HANDLE>(source.waitHandle());
        notifier           = std::make_unique<QWinEventNotifier>(event);
        QObject::connect(notifier.get(), &QWinEventNotifier::activated, notifier.get(), [this](HANDLE) {
            deliverWakeup();
        });
#else
        notifier = std::make_unique<QSocketNotifier>(source.readDescriptor(), QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, notifier.get(),
                         [this](QSocketDescriptor, QSocketNotifier::Type) { deliverWakeup(); });
#endif
    }

    ~Impl()
    {
        // Removed before the source: after the source restores the handlers nothing writes the wakeup this notifier
        // drains.
        notifier.reset();
    }

    /**
     * @brief Drains one platform wakeup and delivers each coalesced request in order.
     */
    void deliverWakeup()
    {
        int             signal  = 0;
        const int       pending = source.takePending(signal);
        if (pending <= 0) {
            return;
        }
        for (int index = 0; index < pending; ++index) {
            on_stop(signal);
        }
    }

    /// Callback run on the application thread, with the signal number.
    std::function<void(int)> on_stop;

    /// Shared process signal source; declares before the notifier so the notifier is destroyed first.
    CliSignalSource source;

#if defined(_WIN32)
    /// Delivers the console-control event on the application thread.
    std::unique_ptr<QWinEventNotifier> notifier;
#else
    /// Delivers the self-pipe wakeup on the application thread.
    std::unique_ptr<QSocketNotifier> notifier;
#endif
};

CliStopWatcher::CliStopWatcher(std::function<void(int)> on_stop)
  : impl(std::make_unique<Impl>(std::move(on_stop)))
{}

CliStopWatcher::~CliStopWatcher() = default;

VN_APPFW_NS_END

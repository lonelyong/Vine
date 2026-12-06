#include <vine/appfw/StartupProgress.hpp>

#include <atomic>

#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_APPFW_NS_BEGIN

namespace
{

/// The process-wide sink; the boot that reports into it owns it.
std::atomic<StartupProgress*> s_current{ nullptr };

} // namespace

struct StartupProgress::Impl {
    /// Foreground host: a boot is the foreground activity of its process, and this is what the presenters render.
    ///
    /// The title is what a task list row says while the boot runs; the stages below move the label, not the title.
    ProgressHost host{ std::stop_source{}, translate("appfw", "Starting") };

    /// The current stage's scope; empty before the first stage.
    ///
    /// ONE handle for both kinds of stage: a counted one takes steps inside it, an indeterminate one takes none (the
    /// scope holds the scale at zero, which every presenter draws as its busy bar), and in either case destroying the
    /// handle advances the bar to the stage's end - dropping it early would complete the stage too soon
    /// (base-progress.md 6.3).
    std::unique_ptr<progress::ProgressScope> stage;

    /// Units already reported for the current stage (reporting thread only).
    double done = 0.0;

    /// Whether the current stage is counted; presenters read it from their own thread.
    std::atomic<bool> counted{ false };

    /**
     * @brief Ends the current stage, reporting whatever it still owes.
     *
     * The handle is destroyed before the next scope resets the indicator, so it can never report into the next stage
     * (base-progress.md 6.2).
     */
    void endStage()
    {
        stage.reset();
        done = 0.0;
    }
};

StartupProgress::StartupProgress()
  : d(new Impl())
{
    // The contract is "at most one per process": a second sink takes over (reporting from the first one still reaches
    // the same presenters, since both report into the progress registry), and the overlap is reported rather than
    // silently resolved - a boot that nests in another boot is a bug in the caller.
    if (StartupProgress* const previous = s_current.exchange(this, std::memory_order_acq_rel); previous != nullptr) {
        VN_LOGW("a second StartupProgress took over while another one was alive: the first one's reports are shadowed");
    }

    // Promoting the host is what makes the startup frame, the status bar and the console show the boot instead of
    // reporting "one more background task is running".
    d->host.setForeground(true);
}

StartupProgress::~StartupProgress()
{
    // Only clear the slot when this sink is the one in it: a sink that was already taken over must not erase its
    // successor (which is exactly what an unconditional store would do).
    StartupProgress* expected = this;
    static_cast<void>(s_current.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel));

    // The host leaves the foreground stack by itself, so a presenter re-sampling the registry sees the operation that
    // was running underneath (normally none) rather than this dying sink.
}

StartupProgress* StartupProgress::current()
{
    return s_current.load(std::memory_order_acquire);
}

std::stop_token StartupProgress::stopToken() const
{
    // The host owns the source; the token follows it, so a boot that is cancelled through the presenter (the status
    // bar's Cancel button calls the same source) is seen here too.
    return d->host.cancelSource().get_token();
}

void StartupProgress::requestCancel()
{
    d->host.cancelSource().request_stop();
}

void StartupProgress::stage(const String& name)
{
    // Ending the current stage advances the bar to its end; the new scope then takes the scale back to zero, so the
    // presenters show their busy bar instead of the finished stage's 100 %.
    d->endStage();
    d->counted.store(false, std::memory_order_release);
    d->stage.reset(new progress::ProgressScope(d->host.scope(name)));
}

void StartupProgress::stage(const String& name, double total)
{
    if (!(total > 0.0)) {
        stage(name);
        return;
    }

    // End the previous stage - counted or not - before the new scope resets, so nothing of it reports into this one.
    d->endStage();
    d->counted.store(true, std::memory_order_release);

    // host.scope() stores the label BEFORE resetting and publishing, so the transition is one visible change: an
    // observer never sees this stage's zero under the previous stage's name.
    d->stage.reset(new progress::ProgressScope(d->host.scope(name, total)));
}

void StartupProgress::setDone(double done)
{
    if (d->stage == nullptr || !d->counted.load(std::memory_order_acquire)) {
        return;
    }

    const double step = done - d->done;
    if (step <= 0.0) {
        return;
    }
    d->done = done;

    // A ProgressRange advances the indicator when it is completed, so taking one step and completing it is the whole
    // update: the scope keeps the stage's local position, the range carries the portion to the indicator.
    progress::ProgressRange step_range = d->stage->next(step);
    step_range.complete();
}

void StartupProgress::setLabel(const String& text)
{
    d->host.setLabel(text);
}

void StartupProgress::complete()
{
    if (d->stage == nullptr) {
        // No stage to complete: the run itself is the stage, and taking it is what tells the presenters the boot is
        // over (a boot that never started a stage would otherwise leave the bar where it was).
        d->stage.reset(new progress::ProgressScope(d->host.scope()));
    }

    // Destroying whichever scope the current stage holds advances the indicator to its end and notifies.
    d->endStage();
    d->counted.store(false, std::memory_order_release);
}

String StartupProgress::label() const
{
    return d->host.label();
}

std::optional<double> StartupProgress::fraction() const
{
    if (!d->counted.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return d->host.indicator().position();
}

VN_APPFW_NS_END

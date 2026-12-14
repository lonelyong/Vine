#pragma once

#include "appfw_global.hpp"

#include <memory>
#include <optional>
#include <stop_token>

#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Startup-phase progress sink: reports what a boot is doing to the startup frame and to any other presenter.
 *
 * A boot is a sequence of stages: the framework reports "initializing the user interface" and "loading plugin xxx",
 * and the application may add its own stages ("restoring the last session"), because only the application knows them.
 * The sink folds all of them into one progress: the label says what is happening right now, and the bar says how far
 * the current stage has come.
 *
 * Two kinds of stage:
 *
 * - a counted stage (stage(name, total)) knows its total, so the bar advances by done/total - the plugin load, which
 *   counts plugins, is the one that matters in practice;
 * - an indeterminate stage (stage(name)) knows what is happening but not how long it takes, so the bar is shown as
 *   busy.
 *
 * Every counted stage starts from zero, so the bar reads "how far this stage has come", not "how much of the whole
 * boot is left": no reporter can know the length of the stages it has not reached yet, and a bar that dips or jumps
 * would be lying.
 *
 * The sink owns a foreground ProgressHost, so the startup progress is not private to the startup frame: the status
 * bar's ProgressPresenter and the headless ConsoleProgressReporter show the same state without any extra wiring.
 *
 * Lifetime: at most one per process, owned by the application and reached through StartupProgress::current().
 * The framework that drives a boot creates it just before the first phase (Application::beginStartupProgress()) and
 * destroys it right after the last one (Application::endStartupProgress(), on every path out of a boot: one that
 * succeeded, was cancelled, failed, or was abandoned because the loop stopped while a phase was waiting). So the last
 * phase still reports into it. Without a sink
 * (StartupProgress::current() == nullptr) every call is a no-op, so boot code may report unconditionally.
 *
 * Thread contract: stage()/setDone()/setLabel()/complete() are called by the reporting thread (the application thread
 * during a boot), while label()/fraction() are read from wherever a presenter runs.
 */
class VN_APPFW_API StartupProgress {
  public:
    /**
     * @brief Creates a sink; Application creates the one a boot reports into.
     */
    StartupProgress();
    /**
     * @brief Destroys the sink; a boot must have ended first (Application::endStartupProgress()).
     */
    ~StartupProgress();

    StartupProgress(const StartupProgress&)            = delete;
    StartupProgress& operator=(const StartupProgress&) = delete;

  public:
    /**
     * @brief Returns the process-wide startup progress sink, or nullptr when there is none.
     *
     * The sink belongs to the startup phase and nothing else: a boot creates it before its first phase and destroys it
     * when the last one is through, so a process that never runs a boot - a test, a tool - never has one. Boot code -
     * the framework's plugin loading as much as the host's own stages, on whichever thread it runs - reports into it
     * here, so a nullptr is simply "nobody is watching, report anyway".
     *
     * @return The sink of the running boot, borrowed; nullptr when there is none.
     */
    static raw_ptr<StartupProgress> current();

  public:
    /**
     * @brief Begins a stage that cannot be counted.
     *
     * @details
     * - The bar is shown as busy: what is happening is known, how long it takes is not.
     * - The scale is reset to zero, so a stage that follows a counted one shows "busy" rather than that stage's
     *   finished 100 %. The previous stage is ended before the reset, so none of its remainder lands here.
     *
     * @param name Status text, e.g. "Finding plugins".
     */
    void stage(const String& name);

    /**
     * @brief Begins a stage that reports how much of it is done.
     *
     * The bar returns to its start and follows setDone(); total <= 0 is equivalent to stage(name).
     *
     * @param name Status text, e.g. "Loading plugins".
     * @param total Number of units the stage consists of.
     */
    void stage(const String& name, double total);

    /**
     * @brief Sets how many units of the current counted stage are done.
     *
     * The count is absolute and not an increment (report 3 of 4 as 3, not as "one more"), which is also what
     * fraction() reports back; a value below what was already reported is ignored, so a reporter that counts
     * out-of-order never makes the bar go backwards.
     *
     * @param done Units done so far.
     */
    void setDone(double done);

    /**
     * @brief Updates the status text without changing how the current stage is counted.
     *
     * This is how "what is happening" is said down to the plugin ("Loading plugins app_shell (2/3)") while the bar keeps
     * following the stage as a whole.
     *
     * @param text The new status text.
     */
    void setLabel(const String& text);

    /**
     * @brief Ends the current stage and fills the bar.
     *
     * Called by the framework once a boot is through (Application::endStartupProgress(), right after the last phase);
     * reporting a further stage afterwards starts over.
     */
    void complete();

  public:
    /**
     * @brief Returns the current status text.
     *
     * @return The status text, possibly empty.
     */
    String label() const;

    /**
     * @brief Returns how far the current counted stage has come, or nothing when the stage cannot be counted.
     *
     * One value, not two: the caller cannot pair a stale flag with a fresh number, and an indeterminate stage is
     * expressed by the absence rather than by a number that must not be read.
     *
     * @return The units done as a fraction of the stage's total, in [0, 1], or std::nullopt for an indeterminate (or
     *         already completed) stage.
     */
    std::optional<double> fraction() const;

    /**
     * @brief Returns the cancellation token of this boot.
     *
     * A boot owns a cancellation source (it is a progress host, and every host has one), which is what a cancel button
     * - the one in the startup frame, the one the status bar shows, or something the host draws itself - requests
     * through requestCancel(). Boot code reads the token here and stops what it is doing: the framework checks it
     * between its own phases and between the plugins it loads, and a plugin that has a long, UI-free stretch can pass
     * it on to whatever runs that work.
     *
     * @return The token; it never stops being valid, and a boot that nobody cancels reports false.
     */
    std::stop_token stopToken() const;

    /**
     * @brief Requests that the boot stops.
     *
     * What the application does with it is the application's: Application::cancelStartup() ends the boot without
     * calling it a failure, releases what the boot had already loaded and stops the main loop with a success code.
     */
    void requestCancel();

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END

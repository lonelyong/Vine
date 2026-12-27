#pragma once

#include <memory>

#include <vine/appfw/appfw_global.hpp>

#include <vine/async/Task.hpp>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

class UserIO;

/**
 * @brief The console host leaf: boots the framework and serves one command line.
 *
 * @details
 * - It serves HOST actions only (`list-commands`, `list-plugins`, `repl`). Session commands need the open document and
 *   view of a running host, so they run only in the host's `repl` command through `CommandManager`, never as a
 *   top-level action. Pre-boot answers (`version`, `help` and standalone product actions) belong to the process runner
 *   `runCliFrontEnd()`; constructing the host directly with one of those invocations is refused as a usage error instead
 *   of re-implementing the answer.
 * - The host declares HostKind::Console and strips `Widgets`: a console process cannot build a widget, while `Render`
 *   stays whatever the product declared (a headless render server is a legal product).
 * - The invocation's host action runs in the boot's serving beat (`started()`), not in startup(): the boot's progress
 *   sink is a foreground ProgressHost, and the command serialization gate refuses ordinary commands while it is
 *   current. The framework's plugin load still runs first, in startup(). When the action is done, the host calls
 *   exit() and the loop stops with the process exit code.
 * - The REPL is a host command (`repl`) registered by this leaf; it is not a plugin and not a second dispatch path.
 * - Stop requests are owned here, not by the framework: a process-wide watcher feeds `requestStop()`, whose resolved
 *   `QuitPolicy` either cancels the live work immediately (`CancelWork`, exit 130/143) or lets it finish
 *   (`WaitForWork`); a second request escalates. The signal handler itself only wakes the application thread, because
 *   calling the framework from a signal handler is undefined; `run()` still owns teardown.
 */
class VN_APPFW_API CliApplication : public Application
{
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Builds the console host from a product configuration and one invocation.
     *
     * @details
     * - `invocation.applyTo()` is expected to have run already (createCliApplication() does it); the host itself maps
     *   no flags.
     * - The constructor creates the QCoreApplication, completes the application initialization, and registers the
     *   `repl` host command.
     *
     * @param config Product configuration; its host profile is the CLI profile.
     * @param invocation Parsed invocation this process serves.
     * @param argc Argument count, as main() received it.
     * @param argv Argument vector, as main() received it.
     */
    CliApplication(const AppConfig& config, CliInvocation invocation, int argc, char** argv);

    ~CliApplication() override;

  public:
    /**
     * @brief Returns the policy this process answers a quit request with.
     *
     * @details
     * - `CancelWork` (the default) stops the running work and exits with the shell's interrupted/terminated status;
     *   `WaitForWork` lets the work finish and exits with the work's own outcome. A signal is always answered from
     *   this value and never prompts.
     * - The value comes from the invocation (`--on-quit=cancel|wait`) or, when the run gave none, from the product's
     *   `AppConfig::quit_policy`.
     *
     * @return The resolved policy.
     */
    QuitPolicy quitPolicy() const;

    /**
     * @brief Reports whether a quit request is being served by "let the work finish".
     *
     * @details
     * - `WaitForWork` and a running command: the command finishes and the host exits with its result. A host command
     *   that loops for the user (the REPL) reads this after each line and ends the session, so a stop request is
     *   served without cancelling anything.
     *
     * @return true once a stop request arrived and the policy is `WaitForWork`.
     */
    bool stopRequested() const;

    /**
     * @brief Reports whether the REPL is parked on its own prompt right now.
     *
     * @details
     * - A wait-policy stop releases that read (nothing would answer it) and leaves every other read alone; this is the
     *   fact that tells the two apart.
     *
     * @param waiting true around the REPL's own `askStringAsync(prompt)`.
     */
    void setReplPromptWaiting(bool waiting);

  private:
    /**
     * @brief Serves one stop request according to the quit policy.
     *
     * @param signal_number The signal that arrived (SIGINT = 2, SIGTERM = 15).
     */
    void requestStop(int signal_number);

  protected:
    vn::async::Task<void> started() override;
    std::unique_ptr<UserIO> createUserIO() override;
};

VN_APPFW_NS_END

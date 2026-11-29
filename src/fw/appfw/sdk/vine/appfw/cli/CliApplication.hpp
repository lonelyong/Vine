#pragma once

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
 * - It is a front end to CommandManager, not a second command system: the command name resolves through the registry,
 *   the remaining tokens are carried into CommandArguments, and CommandRequirements decide whether the body runs.
 * - The host declares HostKind::Console and strips `Widgets`: a console process cannot build a widget, while `Render`
 *   stays whatever the product declared (a headless render server is a legal product).
 * - The intent runs in the boot's serving beat (`started()`), not in startup(): the boot's progress sink is a foreground
 *   ProgressHost, and the command serialization gate refuses ordinary commands while it is current. The framework's
 *   plugin load still runs first, in startup(). When the intent is done, the host calls exit() and the loop stops with
 *   the process exit code.
 * - The REPL is a host command (`repl`) registered by this leaf; it is not a plugin and not a second dispatch path.
 * - Ctrl-C is owned here, not by the framework: a process-wide watcher turns SIGINT into `cancelAll()`, unblocks a read
 *   parked on stdin and calls `exit(130)`. The signal handler itself only wakes the application thread, because calling
 *   the framework from a signal handler is undefined; `run()` still owns teardown.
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

  protected:
    vn::async::Task<void> started() override;
    UserIO*               createUserIO() override;
};

VN_APPFW_NS_END

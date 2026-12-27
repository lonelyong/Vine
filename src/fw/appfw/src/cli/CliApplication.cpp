#include <vine/appfw/cli/CliApplication.hpp>

#include <filesystem>
#include <atomic>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QCoreApplication>

#include <vine/String.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/UserIO.hpp>

#include "../ApplicationData.hpp"
#include "../ConsoleUserIO.hpp"
#include "CliListing.hpp"
#include "CliReplCommand.hpp"
#include "CliResult.hpp"
#include "CliStopWatcher.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief The CLI's application data: the invocation the host serves.
 *
 * @details
 * - The invocation must be available while the base constructor runs initialize(), because createUserIO() reads
 *   `--non-interactive` and the progress switches from it. A derived data block is the framework's way to hand a leaf's
 *   state to a virtual called during construction.
 */
struct CliApplicationData final : ApplicationData
{
    explicit CliApplicationData(CliInvocation value)
      : invocation(std::move(value))
    {}

    CliInvocation invocation;

    /// What a quit request nobody can answer does; resolved from the invocation and the product's default.
    QuitPolicy quit_policy = QuitPolicy::CancelWork;

    /// The signal number of a received quit request while `WaitForWork` is serving it; 0 when none.
    /// Atomic because the callback runs on the application thread while a resumed REPL line may read it on a worker.
    std::atomic<int> stop_signal{ 0 };

    /// true while the REPL is parked on its own prompt; a wait-policy stop releases that read, and only that read.
    std::atomic<bool> repl_prompt_waiting{ false };

    /// Process-wide stop-request watcher; destroyed before the base's QCoreApplication (ApplicationData declares it
    /// first, so it is destroyed last), and with it the notifier that runs on that application object's dispatcher.
    std::unique_ptr<CliStopWatcher> stop;
};

VN_OBJECT_META_IMPL(CliApplication, Application)

namespace
{

/**
 * @brief Returns the executable name for usage messages; a fixture without argv[0] falls back to the product's display name.
 */
String programName(const ApplicationData& data, const String& fallback)
{
    if (data.argc <= 0 || data.argv == nullptr || data.argv[0] == nullptr) {
        return fallback;
    }

    const std::filesystem::path path(String::fromUtf8(data.argv[0]).as_std_u8str());
    const String                name(path.filename().u8string());
    return name.empty() ? fallback : name;
}

/**
 * @brief Writes one result text to stdout, adding the newline the caller may have omitted.
 */
void writeStdout(const String& text)
{
    std::cout << text.as_std_str();
    if (text.as_std_str().empty() || text.as_std_str().back() != '\n') {
        std::cout << '\n';
    }
    std::cout.flush();
}

/**
 * @brief Writes a usage diagnostic and the hint, as the process contract expects (exit code 2 follows).
 */
void writeUsageError(const String& program, const String& error)
{
    std::cerr << program.as_std_str() << ": " << error.as_std_str() << '\n';
    std::cerr << "Run '" << program.as_std_str() << " help' for the actions." << std::endl;
}

/**
 * @brief Maps a command result to the process exit code (R8).
 */
CliExitCode exitCodeFor(CommandStatus status)
{
    switch (status) {
    case CommandStatus::Success: return CliExitCode::Success;
    case CommandStatus::Failed: return CliExitCode::Failed;
    case CommandStatus::NotApplicable: return CliExitCode::NotApplicable;
    case CommandStatus::Cancelled: return CliExitCode::Cancelled;
    case CommandStatus::InvalidArguments: return CliExitCode::Usage;
    }
    return CliExitCode::Failed;
}

/**
 * @brief Builds the listing header facts from the running application.
 */
CliListingContext listingContext(const Application& app)
{
    CliListingContext context;
    context.product                   = app.appInfo().name;
    context.product_id                = app.productId();
    context.host_kind                 = app.host().kind;
    context.capabilities              = app.host().capabilities;
    context.plugin_directory          = PluginManager::builtInPluginDirectory();
    context.product_plugin_directory  = PluginManager::productPluginDirectory();
    return context;
}

} // namespace

CliApplication::CliApplication(const AppConfig& config, CliInvocation invocation, int argc, char** argv)
  : Application(new CliApplicationData(std::move(invocation)), config, argc, argv)
{
    // The console leaf owns a QCoreApplication, not a QApplication: the process must be able to run on a machine with no
    // display, and the base class cannot know which Qt application object a leaf wants.
    dptr()->app = std::make_unique<QCoreApplication>(dptr()->argc, dptr()->argv);

    // What a quit request does is the POLICY's answer, not a per-signal rule: CancelWork stops the work and ends the
    // process, WaitForWork lets the work finish and ends it with the work's own outcome. A second request always
    // escalates. The watcher delivers on this thread; the handler itself only counts and wakes it (see CliStopWatcher).
    auto* data = static_cast<CliApplicationData*>(dptr());
    data->quit_policy = data->invocation.quit_policy.value_or(config.quit_policy);
    data->stop        = std::make_unique<CliStopWatcher>([this](int signal_number) { requestStop(signal_number); });

    initialize(config);

    // The host command is registered before any plugin loads, so a plugin cannot take the name and the shell is
    // available even with --no-plugins.
    static_cast<void>(commandManager()->registerCommand<CliReplCommand>(u8"repl"));
}

CliApplication::~CliApplication() = default;

QuitPolicy CliApplication::quitPolicy() const
{
    return static_cast<const CliApplicationData*>(dptr())->quit_policy;
}

bool CliApplication::stopRequested() const
{
    return static_cast<const CliApplicationData*>(dptr())->stop_signal.load(std::memory_order_acquire) != 0;
}

void CliApplication::setReplPromptWaiting(bool waiting)
{
    static_cast<CliApplicationData*>(dptr())->repl_prompt_waiting.store(waiting, std::memory_order_relaxed);
}

void CliApplication::requestStop(int signal_number)
{
    auto* data = static_cast<CliApplicationData*>(dptr());

    const int exit_code = signal_number == 15 /* SIGTERM */ ? static_cast<int>(CliExitCode::Terminated)
                                                          : static_cast<int>(CliExitCode::Cancelled);

    // CancelWork is "stop it now"; a second request is the caller insisting. Both cancel the work and end the process
    // with the shell's status for the signal - a cancelled stop must never look like a completed one.
    const bool first_request = data->stop_signal.exchange(signal_number, std::memory_order_acq_rel) == 0;
    if (data->quit_policy == QuitPolicy::CancelWork || !first_request) {
        if (CommandManager* commands = commandManager(); commands != nullptr) {
            commands->cancelAll();
        }
        if (UserIO* io = userIO(); io != nullptr) {
            io->cancelPendingInput();
        }
        exit(exit_code);
        return;
    }

    // WaitForWork, first request: the running work finishes, and the host exits with that work's outcome (the one-shot
    // intent and the REPL both report it). Only a REPL parked on its OWN prompt is released - that read is not work,
    // and nothing would ever answer it; a read a running command is serving stays parked, because the policy says
    // "let the work finish".
    if (data->repl_prompt_waiting.load(std::memory_order_relaxed)) {
        if (UserIO* io = userIO(); io != nullptr) {
            io->cancelPendingInput();
        }
    }
}

std::unique_ptr<UserIO> CliApplication::createUserIO()
{
    const CliInvocation& invocation = static_cast<CliApplicationData*>(dptr())->invocation;

    auto io = std::make_unique<ConsoleUserIO>();
    io->setNonInteractive(invocation.non_interactive);
    // The CLI owns the process streams: a result goes to stdout, a progress line is a diagnostic on stderr. `--quiet`
    // and a document run suppress the progress lines; a document run also switches the human result channel OFF,
    // because its document is the run's answer - a command that answers in text declares that text as an output.
    // A query's `--json` asks for that action's own document, so it suppresses the progress lines the same way.
    const bool document = !invocation.format.empty() || invocation.json;
    io->setProgressToStderr(true);
    io->setProgressEnabled(!invocation.quiet && !document);
    io->setResultEnabled(!document);
    return io;
}

vn::async::Task<void> CliApplication::started()
{
    // The framework's plugin load already ran in startup(); this beat is the first one where a top-level command is
    // admitted, because the startup progress sink (a foreground ProgressHost) was closed before it.
    auto* const          data       = static_cast<CliApplicationData*>(dptr());
    const CliInvocation& invocation = data->invocation;
    const String         program    = programName(*dptr(), appInfo().name);

    switch (invocation.action) {
    case CliAction::Help:
        writeStdout(cliHelpText(program, invocation.help_action));
        exit(static_cast<int>(CliExitCode::Success));
        co_return;

    case CliAction::Version:
        writeStdout(invocation.json ? cliVersionJson(appInfo()) : cliVersionText(appInfo()));
        exit(static_cast<int>(CliExitCode::Success));
        co_return;

    case CliAction::ProductAction:
        // A product action is a complete standalone job served by the product front end before the host exists; a
        // host constructed with one is a caller error rather than a command to dispatch.
        writeUsageError(program, String(u8"a product action is served before the application host exists"));
        exit(static_cast<int>(CliExitCode::Usage));
        co_return;

    case CliAction::ListPlugins: {
        // A listing is a query of the filesystem as it is now; the load already discovered once, but a rescan makes
        // the answer independent of whether this run loaded anything at all (--no-plugins).
        pluginManager()->rescan();
        const std::vector<PluginEntry> entries = pluginManager()->pluginEntries();
        const CliListingContext        context = listingContext(*this);
        writeStdout(invocation.json ? cliPluginListJson(context, entries)
                                   : cliPluginListText(context, entries, static_cast<ConsoleUserIO*>(userIO())->terminalColumns()));
        exit(static_cast<int>(CliExitCode::Success));
        co_return;
    }

    case CliAction::ListCommands: {
        CommandTarget target;
        target.document = documentManager() != nullptr ? documentManager()->current() : nullptr;

        const CommandAvailabilityContext           command_context = makeCommandAvailabilityContext(this, target);
        const std::vector<CommandInfo> infos           = commandManager()->commandInfos();
        std::vector<CliCommandRow>     rows;
        rows.reserve(infos.size());
        for (const CommandInfo& info : infos) {
            const std::optional<CommandFlags> flags = commandManager()->commandFlags(info.name);
            // The DECLARED answer: a listing walks every registered command, and building each one to ask its dynamic
            // half would run N factories for a query. The row says so; the binding asks the full answer for the item
            // the user is looking at.
            rows.push_back(CliCommandRow{ info,
                                          flags.value_or(CommandFlags::None),
                                          commandManager()->declaredCommandAvailability(info.name, command_context) });
        }

        const CliListingContext context = listingContext(*this);
        writeStdout(invocation.json ? cliCommandListJson(context, rows) : cliCommandListText(context, rows));
        exit(static_cast<int>(CliExitCode::Success));
        co_return;
    }

    case CliAction::Repl: {
        if (userIO() == nullptr || !userIO()->isInteractive()) {
            writeUsageError(program, String(u8"no action given and stdin is not a terminal"));
            exit(static_cast<int>(CliExitCode::Usage));
            co_return;
        }
        const CommandResult result = co_await commandManager()->executeCommandAsync(String(u8"repl"), CommandTarget{});
        cliPrintResult(result, {}, static_cast<ConsoleUserIO*>(userIO())->terminalColumns());
        exit(static_cast<int>(exitCodeFor(result.status())));
        co_return;
    }

    case CliAction::Exec: {
        // The name is not pre-checked here: the manager answers an unknown name with InvalidArguments, and dispatch
        // must also be reached for a host query such as `help <command>` (G1: one lookup, one answer).
        CommandTarget target;
        target.document = documentManager() != nullptr ? documentManager()->current() : nullptr;

        // The requested document is resolved BEFORE the run, so a name nobody registered refuses the line instead of
        // running the command for an answer no host can print. The manager owns the format and lends its serializer
        // for the run.
        rptr<const ICommandOutputSerializer> serializer = nullptr;
        if (!invocation.format.empty()) {
            serializer = commandManager()->commandOutputSerializer(invocation.format);
            if (serializer == nullptr) {
                std::string installed;
                for (const CommandOutputSerializerInfo& row : commandManager()->commandOutputSerializers()) {
                    if (!installed.empty()) {
                        installed += ", ";
                    }
                    installed += row.name.as_std_str();
                }
                writeUsageError(program, String(u8"no output format is named '") + invocation.format + u8"'; installed: "
                                             + String::fromUtf8(installed));
                exit(static_cast<int>(CliExitCode::Usage));
                co_return;
            }
        }

        // The declaration is read BEFORE the run: it is what gives the result's shaped outputs their headers, and a
        // plugin that unloads while the command runs must not change how the answer it already produced is rendered.
        // A host query such as `help` declares none, which is the empty span a result with no declared outputs renders
        // with.
        const std::vector<CommandOutput> declared =
            commandManager()->commandOutputs(invocation.command).value_or(std::vector<CommandOutput>{});

        const CommandResult result =
            co_await commandManager()->executeCommandAsync(invocation.command, invocation.arguments, target);
        if (serializer != nullptr) {
            // stdout for every status: the document IS the answer, and the process exit code carries the outcome.
            writeStdout(serializer->serialize(result, declared));
        }
        else {
            // The CLI host's UserIO is the ConsoleUserIO createUserIO() built, so the medium reports its own width.
            cliPrintResult(result, declared, static_cast<ConsoleUserIO*>(userIO())->terminalColumns());
        }
        exit(static_cast<int>(exitCodeFor(result.status())));
        co_return;
    }
    }

    co_return;
}

VN_APPFW_NS_END

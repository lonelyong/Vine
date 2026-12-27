#include <vine/apps/ProductRun.hpp>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <iostream>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <vine/String.hpp>

#include <vine/apps/ProductIdentity.hpp>
#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/cli/CliAppBuilder.hpp>
#include <vine/appfw/cli/CliApplication.hpp>
#include <vine/appfw/cli/CliOptions.hpp>
#include <vine/appfw/gui/GuiAppBuilder.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

#include <vine/crash/CrashHandler.hpp>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

namespace vn::apps {

namespace {

/**
 * @brief Returns the identity the process-level services use when they name a file.
 *
 * @details
 * - A crash report and a log file belong to a PRODUCT, not to one front end: the GUI and the console front end of the same
 *   product share the data directory, so using the application name would make the two overwrite each other's reports.
 * - The product id is the stable, path-safe spelling; a product without one falls back to the process name.
 *
 * @param config Product manifest.
 * @return The product id, or the process name when no product was declared.
 */
String processIdentity(const appfw::AppConfig& config)
{
    return config.product_id.empty() ? config.name : config.product_id;
}

/**
 * @brief Returns the log file name under `<data>/logs`, derived from the process identity.
 *
 * @param config Product manifest.
 * @return `<product-id>.log`, or `<process-name>.log` when no product was declared.
 */
String logFileName(const appfw::AppConfig& config)
{
    String name = processIdentity(config);
    if (name.empty()) {
        name = String(u8"vine");
    }
    name += u8".log";
    return name;
}

/**
 * @brief Installs the process crash handler before any host object exists.
 *
 * @details
 * - The report is installed first, so a crash in Qt initialization, plugin loading, a startup phase or a render loop leaves
 *   one report with the same identity line.
 * - The module stays application-agnostic: it is handed the name and the line composed here.
 *
 * @param config Product manifest.
 */
void installCrashHandler(const appfw::AppConfig& config)
{
    vn::crash::Config crash_config;
    crash_config.app_name = processIdentity(config);
    crash_config.context  = { crashIdentityLine(config.info) };
    vn::crash::install(crash_config);
}

/**
 * @brief Returns the executable name shown in usage and error messages.
 *
 * @param argv     Argument vector, as main() received it.
 * @param fallback Name to print when argv carries none: the product's display name, because the executable's file name
 *                 is the build's fact (`vn_add_product(... NAME)`) and is not repeated here.
 * @return The file name of argv[0], or `fallback` when it is absent.
 */
String programName(char** argv, const String& fallback)
{
    if (argv == nullptr || argv[0] == nullptr) {
        return fallback;
    }
    const std::filesystem::path path(String::fromUtf8(argv[0]).as_std_u8str());
    const String                name(path.filename().u8string());
    return name.empty() ? fallback : name;
}

/**
 * @brief Installs the `VN_BOOT_TIMING` probe that reports the longest application-thread stall during the boot.
 *
 * @details
 * - The probe is a diagnostic of the boot sequence, not of a product: a 10 ms timer records the longest gap between
 *   ticks on the application thread and prints one line 1500 ms after start, so the reading lines up with the boot's
 *   own log lines (plugin load, surface attach, first present) instead of guessing which stage it was.
 * - Off unless the environment variable is set; nothing runs in a normal process.
 */
void installBootTimingProbe()
{
    if (!qEnvironmentVariableIsSet("VN_BOOT_TIMING")) {
        return;
    }

    static QElapsedTimer since_start;
    static qint64        last_tick     = 0;
    static qint64        worst_gap     = 0;
    static qint64        worst_gap_end = 0;
    since_start.start();

    auto* watch = new QTimer(QCoreApplication::instance());
    watch->setInterval(10);
    QObject::connect(watch, &QTimer::timeout, QCoreApplication::instance(), [] {
        const qint64 now = since_start.elapsed();
        const qint64 gap = now - last_tick;
        last_tick        = now;
        if (gap > worst_gap) {
            worst_gap     = gap;
            worst_gap_end = now;
        }
    });
    watch->start();

    QTimer::singleShot(1500, QCoreApplication::instance(), [] {
        std::fprintf(stderr,
                     "[boot-timing] application thread max continuous occupancy: %lld ms ending %lld ms after start\n",
                     static_cast<long long>(worst_gap),
                     static_cast<long long>(worst_gap_end));
    });
}

} // namespace

int runGuiFrontEnd(const appfw::AppConfig& config, int argc, char** argv)
{
    installCrashHandler(config);

    auto app = appfw::gui::createGuiApplication(config, argc, argv);

    // The log location is application knowledge (the data directory exists only after the host is built), so it is an
    // initialization step here rather than a startup phase: it neither waits for the loop nor belongs on the splash.
    vn::logging::initDefault(vn::logging::LogConfig{
        .level = vn::logging::LogLevel::Info,
        .sinks = {
            vn::logging::LogSink::console(),
            vn::logging::LogSink::dailyFile(app->dataDirectory() / "logs"
                                            / std::filesystem::path(logFileName(config).as_std_u8str())),
        },
    });

    installBootTimingProbe();
    return app->run();
}

int runCliFrontEnd(const appfw::AppConfig& config, int argc, char** argv,
                   std::span<const appfw::CliProductAction> product_actions)
{
    const String                     program = programName(argv, config.info.name);
    const appfw::CliParseResult      parsed  = appfw::parseCliInvocation(argc, argv, product_actions);

    // The pre-boot answers come first: no QCoreApplication, no configuration read, no data directory, no crash handler.
    if (!parsed.ok) {
        std::cerr << program.as_std_str() << ": " << parsed.error.as_std_str() << '\n';
        std::cerr << "Run '" << program.as_std_str() << " help' for the actions." << std::endl;
        return static_cast<int>(appfw::CliExitCode::Usage);
    }
    if (parsed.invocation.action == appfw::CliAction::Version) {
        std::cout << (parsed.invocation.json ? appfw::cliVersionJson(config.info) : appfw::cliVersionText(config.info)).as_std_str()
                  << std::endl;
        return static_cast<int>(appfw::CliExitCode::Success);
    }
    if (parsed.invocation.action == appfw::CliAction::Help) {
        std::cout << appfw::cliHelpText(program, parsed.invocation.help_action, product_actions).as_std_str() << std::endl;
        return static_cast<int>(appfw::CliExitCode::Success);
    }

    // A product action is a complete standalone job: it needs no Application, QCoreApplication, plugin load,
    // document or view. The front end declared it explicitly in product_actions; the shared parser only carried
    // its tokens verbatim.
    if (parsed.invocation.action == appfw::CliAction::ProductAction) {
        const appfw::CliProductAction* product = nullptr;
        for (const appfw::CliProductAction& candidate : product_actions) {
            if (candidate.name == parsed.invocation.product_action) {
                product = &candidate;
                break;
            }
        }
        if (product == nullptr || !product->run) {
            std::cerr << program.as_std_str() << ": product action '" << parsed.invocation.product_action.as_std_str()
                      << "' is not available" << std::endl;
            return static_cast<int>(appfw::CliExitCode::Usage);
        }
        if (!parsed.invocation.product_arguments.empty()) {
            const String& first = parsed.invocation.product_arguments.front();
            if (first == u8"--help" || first == u8"-h") {
                std::cout << appfw::cliHelpText(program, product->name, product_actions).as_std_str() << std::endl;
                return static_cast<int>(appfw::CliExitCode::Success);
            }
        }
        try {
            installCrashHandler(config);
            const appfw::CliProductActionOutcome outcome =
              product->run(std::span<const String>(parsed.invocation.product_arguments));
            if (!outcome.output.empty()) {
                std::cout << outcome.output.as_std_str();
                if (outcome.output.as_std_str().back() != '\n') {
                    std::cout << '\n';
                }
                std::cout.flush();
            }
            if (!outcome.diagnostic.empty()) {
                std::cerr << outcome.diagnostic.as_std_str();
                if (outcome.diagnostic.as_std_str().back() != '\n') {
                    std::cerr << '\n';
                }
                std::cerr.flush();
            }
            return static_cast<int>(outcome.code);
        }
        catch (const std::exception& error) {
            std::cerr << program.as_std_str() << ": " << error.what() << std::endl;
            return static_cast<int>(appfw::CliExitCode::Failed);
        }
    }

    try {
        installCrashHandler(config);

        // Diagnostics go to stderr; a query's result or a command's output stays on stdout. The sink is installed
        // BEFORE the host exists: Application's initialize() logs the language decision, and a sink installed after
        // the constructor cannot filter a line that was already written. A one-shot run is a filter, so it is quiet
        // on success (Warn) and only --verbose/--debug raise the level.
        vn::logging::LogLevel level = vn::logging::LogLevel::Warn;
        if (parsed.invocation.quiet) {
            level = vn::logging::LogLevel::Error;
        }
        else if (parsed.invocation.debug) {
            level = vn::logging::LogLevel::Debug;
        }
        else if (parsed.invocation.verbose) {
            level = vn::logging::LogLevel::Info;
        }
        vn::logging::initDefault(vn::logging::LogConfig{ .level = level,
                                                         .sinks = { vn::logging::LogSink::console() } });

        auto app = appfw::createCliApplication(config, parsed.invocation, argc, argv);
        return app->run();
    }
    catch (const std::exception& error) {
        std::cerr << program.as_std_str() << ": " << error.what() << std::endl;
        return static_cast<int>(appfw::CliExitCode::Failed);
    }
}

} // namespace vn::apps

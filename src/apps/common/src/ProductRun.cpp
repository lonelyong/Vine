#include <vine/apps/ProductRun.hpp>

#include <cstdio>
#include <exception>
#include <filesystem>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <vine/String.hpp>

#include <vine/apps/ProductIdentity.hpp>
#include <vine/appfw/cli/CliFrontEnd.hpp>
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
    // Product-specific process service: the crash report carries the product's identity. The framework CLI runner owns
    // parsing, pre-boot answers, the action lifecycle, console logging, streams and exit codes, and calls this hook
    // only for a product action or host action, never for a pre-boot answer.
    appfw::CliProcessHooks hooks;
    hooks.prepare = [&config](const appfw::AppConfig&, const appfw::CliInvocation&) { installCrashHandler(config); };
    return appfw::runCliFrontEnd(config, product_actions, argc, argv, hooks);
}

} // namespace vn::apps

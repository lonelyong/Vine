#pragma once

#include <span>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

namespace vn::apps {

/**
 * @brief Runs a GUI product front end: process services, the host leaf and the event loop.
 *
 * @details
 * - The standard boot every installed front end shares: install the crash identity, build the application through
 *   `gui::createGuiApplication()`, point the process log at `<data>/logs/<product-id>.log` and run it.
 * - The caller declares the product (identity, splash, `Render` capability, about facts) and calls this once; the
 *   sequence inside is framework-owned, so a second front end cannot order it differently (G1, G3).
 * - The boot-timing probe (`VN_BOOT_TIMING=1`) is installed here because it measures this sequence, not any product feature.
 *
 * @warning
 * - The crash handler belongs to the process and is installed BEFORE the host exists, so a crash during Qt
 *   initialization, plugin loading or the first frame leaves the same report.
 * - The log sink needs the application's data directory, so it is installed after construction: anything that logs
 *   during construction cannot reach the file sink.
 *
 * @param config Product manifest; must name the application, and its `product_id` selects the plugin domain and the log file name.
 *               The GUI leaf adds `Widgets`; the product states `Render` itself when it has a backend.
 * @param argc   Argument count, as main() received it.
 * @param argv   Argument vector, as main() received it.
 * @return The process exit code from `Application::run()`.
 */
int runGuiFrontEnd(const appfw::AppConfig& config, int argc, char** argv);

/**
 * @brief Runs a console product front end: the pre-boot answers, process services, the host leaf and the event loop.
 *
 * @details
 * - Delegates to `appfw::runCliFrontEnd`: the framework owns parsing, pre-boot answers, standalone product actions,
 *   the process runner, console logging, streams and exit codes. This wrapper supplies the product's crash identity
 *   as a `CliProcessHooks::prepare` callback (no host, configuration read or data directory).
 * - `version` and `help` are answered before an application exists: no `QCoreApplication`, no configuration read,
 *   no data directory and no crash handler (appfw-app-hosts.md C6 / R1).
 * - A usage error, an uncaught exception and the host's own result all map to the framework's exit codes.
 *
 * @param config          Product manifest; `AppInfo::name` is both the `version` action's line and the fallback program name
 *                        when `argv[0]` carries none.
 * @param argc            Argument count, as main() received it.
 * @param argv            Argument vector, as main() received it.
 * @param product_actions Explicit standalone product actions this front end declares (e.g. `convert`). They answer
 *                        before an Application exists and own their declared arguments/outputs; session commands are
 *                        not product actions and still run through `exec` / the REPL.
 * @return The process exit code from `appfw::runCliFrontEnd`.
 */
int runCliFrontEnd(const appfw::AppConfig& config, int argc, char** argv,
                   std::span<const appfw::CliProductAction> product_actions = {});

} // namespace vn::apps

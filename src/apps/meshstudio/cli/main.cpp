#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/StartupProgress.hpp>
#include <vine/appfw/cli/CliAppBuilder.hpp>
#include <vine/appfw/cli/CliApplication.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

#include <vine/crash/CrashHandler.hpp>

#include <vine/logging/Log.hpp>
#include <vine/logging/LogSink.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

using vn::String;

namespace
{

/**
 * @brief Returns the executable name shown in usage and error messages.
 *
 * @param argv     Argument vector, as main() received it.
 * @param fallback Name to print when argv carries none: the product's display name, because the executable's
 *                 file name is the build's fact (vn_add_product(... NAME)) and is not repeated here.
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

} // namespace

int main(int argc, char** argv)
{
    // Mesh Studio's console front end: one product (the meshstudio id, inherited from the product root one
    // directory up) and two front ends, so a product plugin installed once serves both. The shared facts
    // (process name "Vine", version, links, credits) come from src/apps/common; this front end contributes
    // only its display name, its description and, from the build, the product id that selects
    // plugins/vine/meshstudio (`vn_add_product(... CONSOLE NAME meshstudio-cli)`). `AppConfig::name` stays
    // "Vine" on purpose: every front end shares the data directory, the plugin registrations and the user's
    // preferences.
    const fw::AppConfig     config = apps::productConfig(apps::ProductIdentity{
        .display_name = u8"Vine Mesh Studio CLI",
        .product_id   = String::fromUtf8(apps::kProductId),
        .description  = u8"Vine mesh conversion and processing",
    });
    const String            program = programName(argv, config.info.name);
    const fw::CliParseResult parsed = fw::parseCliInvocation(argc, argv);

    // The pre-boot answers come first: no QCoreApplication, no configuration read, no data directory, no crash
    // handler.
    if (!parsed.ok) {
        std::cerr << program.as_std_str() << ": " << parsed.error.as_std_str() << '\n';
        std::cerr << fw::cliHelpText(program).as_std_str() << std::endl;
        return static_cast<int>(fw::CliExitCode::Usage);
    }
    if (parsed.invocation.intent == fw::CliIntent::Version) {
        std::cout << (parsed.invocation.json ? fw::cliVersionJson(config.info) : fw::cliVersionText(config.info)).as_std_str()
                  << std::endl;
        return static_cast<int>(fw::CliExitCode::Success);
    }
    if (parsed.invocation.intent == fw::CliIntent::Help) {
        std::cout << fw::cliHelpText(program).as_std_str() << std::endl;
        return static_cast<int>(fw::CliExitCode::Success);
    }

    // Crash identity belongs to the process and is installed before the host exists: a crash in Qt
    // initialization, the plugin load or a command leaves one report with the same identity line.
    {
        vn::crash::Config crash_config;
        crash_config.app_name = String::fromUtf8(apps::kProductId);
        crash_config.context  = { apps::crashIdentityLine(config.info) };
        vn::crash::install(crash_config);
    }

    try {
        auto app = fw::createCliApplication(config, parsed.invocation, argc, argv);

        // Diagnostics go to stderr; a query's result or a command's output stays on stdout.
        vn::logging::LogLevel level = vn::logging::LogLevel::Info;
        if (parsed.invocation.quiet) {
            level = vn::logging::LogLevel::Warn;
        }
        else if (parsed.invocation.verbose) {
            level = vn::logging::LogLevel::Debug;
        }
        vn::logging::initDefault(vn::logging::LogConfig{ .level = level,
                                                         .sinks = { vn::logging::LogSink::console() } });

        return app->run();
    }
    catch (const std::exception& error) {
        std::cerr << program.as_std_str() << ": " << error.what() << std::endl;
        return static_cast<int>(fw::CliExitCode::Failed);
    }
}

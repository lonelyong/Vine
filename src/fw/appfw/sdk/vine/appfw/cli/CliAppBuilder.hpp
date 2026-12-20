#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <memory>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

class CliApplication;

/**
 * @brief Builds the console host from a product configuration and one invocation.
 *
 * @details
 * - Applies the invocation to a copy of the configuration (persistence, plugin policy, paths), sets the console host
 *   profile, applies the process-wide skip list and plugin directory, and constructs the application.
 * - The invocation is applied here, once: main declares the product, and no later layer re-reads the flags.
 *
 * @param config Product configuration.
 * @param invocation Parsed invocation; taken over by the application.
 * @param argc Argument count, as main() received it.
 * @param argv Argument vector, as main() received it.
 * @return The initialized console application.
 */
VN_APPFW_API std::unique_ptr<CliApplication> createCliApplication(const AppConfig& config,
                                                                  CliInvocation    invocation,
                                                                  int              argc,
                                                                  char**           argv);

VN_APPFW_NS_END

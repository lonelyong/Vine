#pragma once

#include <vine/String.hpp>

#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/cli/CliOptions.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/**
 * @brief Returns the executable name shown in usage and diagnostics.
 *
 * @param argc     Argument count, as main() received it.
 * @param argv     Argument vector, as main() received it.
 * @param fallback Name to print when argv carries none: the product display name, because the executable's file name is
 *                 the build's fact and is not repeated by the front end.
 * @return The file name of argv[0], or @p fallback when it is absent.
 */
VN_APPFW_API String cliProgramName(int argc, char** argv, const String& fallback);

/**
 * @brief Writes one complete stdout text block, adding a terminating newline when the text has none.
 *
 * @param text Text to write; empty writes nothing.
 */
VN_APPFW_API void cliWriteStdout(const String& text);

/**
 * @brief Writes one complete stderr diagnostic block, adding a terminating newline when the text has none.
 *
 * @param text Text to write; empty writes nothing.
 */
VN_APPFW_API void cliWriteStderr(const String& text);

/**
 * @brief Writes a usage diagnostic and the process action hint to stderr.
 *
 * @param program Program name used as the diagnostic prefix and in the hint.
 * @param error   Diagnostic, possibly carrying generated action usage on later lines.
 */
VN_APPFW_API void cliWriteUsageError(const String& program, const String& error);

/**
 * @brief Maps a command/action status to the process exit-code contract.
 *
 * @param status Result status.
 * @return The process exit code.
 */
VN_APPFW_API CliExitCode cliExitCodeFor(CommandStatus status);

} // namespace detail

VN_APPFW_NS_END

#include "CliProcess.hpp"

#include <filesystem>
#include <iostream>
#include <mutex>
#include <ostream>
#include <utility>

VN_APPFW_NS_BEGIN

namespace detail
{

namespace
{

/// Serialises the framework's process-stream writes across the main and observer threads.
std::mutex s_output_mutex;

/**
 * @brief Writes one text block and flushes it, ensuring it ends with a newline when non-empty.
 */
void writeBlock(std::ostream& stream, const String& text)
{
    if (text.empty()) {
        return;
    }
    std::lock_guard lock(s_output_mutex);
    const std::string bytes = text.as_std_str();
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (bytes.back() != '\n') {
        stream.put('\n');
    }
    stream.flush();
}

} // namespace

String cliProgramName(int argc, char** argv, const String& fallback)
{
    if (argc <= 0 || argv == nullptr || argv[0] == nullptr) {
        return fallback;
    }
    const std::filesystem::path path(String::fromUtf8(argv[0]).as_std_u8str());
    const String                name(path.filename().u8string());
    return name.empty() ? fallback : name;
}

void cliWriteStdout(const String& text)
{
    writeBlock(std::cout, text);
}

void cliWriteStderr(const String& text)
{
    writeBlock(std::cerr, text);
}

void cliWriteUsageError(const String& program, const String& error)
{
    String text = program + u8": " + error;
    text += String(u8"\nRun '") + program + u8" help' for the actions.";
    cliWriteStderr(text);
}

CliExitCode cliExitCodeFor(CommandStatus status)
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

} // namespace detail

VN_APPFW_NS_END

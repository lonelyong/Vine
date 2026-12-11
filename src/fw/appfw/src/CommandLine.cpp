#include "CommandLine.hpp"

#include <utility>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>

VN_APPFW_NS_BEGIN

CommandLineSplit splitCommandLine(const String& line)
{
    // The bound is read BEFORE the split (C14): the order is the rule, not the comparison, and this is the one place
    // it is expressed - for the dispatch entry and for the hosts that ask what the same line declares.
    if (line.size() > kMaxCommandLineLength) {
        CommandLineSplit over_long;
        over_long.status = CommandLineSplitStatus::TooLong;
        return over_long;
    }

    CommandLineSplit split;
    split.tokens = tokenizeCommandLine(line);
    if (!split.tokens.empty()) {
        split.status = CommandLineSplitStatus::Split;
    }
    return split;
}

std::optional<std::vector<CommandOutput>> commandOutputsForLine(const CommandManager& manager, const String& line)
{
    const CommandLineSplit split = splitCommandLine(line);
    if (split.status != CommandLineSplitStatus::Split) {
        return std::nullopt;
    }
    return manager.commandOutputs(split.tokens.front());
}

VN_APPFW_NS_END

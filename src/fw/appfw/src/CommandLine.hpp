#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/Command.hpp>

VN_APPFW_NS_BEGIN

class CommandManager;

/**
 * @brief Longest command line, in characters: the text typed into the text entry, or the argument text a
 * programmatic carrier holds (tokens / value spellings summed; the command name is not counted).
 *
 * @details
 * - One bound for the whole line, not one per parameter: the history keeps at most maxHistoryEntries() records, so a
 *   line bound also bounds the history's text, and it covers any single argument without a second per-parameter rule
 *   (D12 of appfw-command-arguments.md).
 * - It is applied BEFORE a line is split (splitCommandLine()), so an over-long text is never materialised as tokens:
 *   input that can never run must not cost the dispatcher, or a host asking what the line declares, the split (C14).
 */
inline constexpr std::size_t kMaxCommandLineLength = 8192;

/**
 * @brief What splitCommandLine() made of a line.
 */
enum class CommandLineSplitStatus : std::uint8_t
{
    /// The line holds at least a command name; `tokens` carries the name and the arguments, in order.
    Split,

    /// The line holds no token: it is blank or only whitespace.
    Empty,

    /// The line is longer than kMaxCommandLineLength and was NOT split.
    TooLong,
};

/**
 * @brief The tokens of one command line, or the reason there are none.
 *
 * @details
 * - The three states stay apart because the two readers report them differently: the text entry refuses `Empty` and
 *   `TooLong` with different sentences, while a host asking what the line declares renders nothing for either.
 *   Collapsing them into an empty token list would make one reader re-derive the reason from the text.
 */
struct CommandLineSplit
{
    /// What the line turned out to be.
    CommandLineSplitStatus status = CommandLineSplitStatus::Empty;

    /// The command name followed by its arguments; empty unless the status is Split.
    std::vector<String> tokens;
};

/**
 * @brief Splits one command line the way the text entry does: the bound first, then the tokens.
 *
 * @details
 * - This is the ONE place the ordering rule is expressed (C14): an over-long line is refused BEFORE it is split, so
 *   neither the dispatch entry nor a host asking what the line declares can materialise tokens for input that can
 *   never run. A reader that checked the bound itself would be a second answer to the same question (G1).
 * - The dialect itself is tokenizeCommandLine(): whitespace separated, double quotes group, backslashes follow the
 *   Windows C runtime rules.
 *
 * @param line Text to split; borrowed for the call.
 * @return The status and, for `Split`, the command name and the arguments.
 */
VN_APPFW_API CommandLineSplit splitCommandLine(const String& line);

/**
 * @brief Returns the outputs the command a LINE names declares.
 *
 * @details
 * - A host that renders a result needs the declaration that gives a shaped answer its field names, and a console
 *   hands it a line rather than a parsed name. This answers that with the same split the text entry dispatches
 *   (splitCommandLine()), so "which command does this line run" is never answered two ways.
 * - Read it BEFORE the dispatch it describes: the declaration a run was started under is the one its result must be
 *   rendered with, and a plugin that unloads while the command runs must not change the headers.
 * - An empty or over-long line, a host query such as `help` and an unknown name answer std::nullopt; a registered
 *   command that declares nothing answers an empty vector, exactly like CommandManager::commandOutputs().
 * - It is module-private on purpose (G12): both hosts that show a result are appfw's own translation units, so this
 *   sits beside CommandResultText.hpp instead of on the SDK surface, which states a declaration by NAME.
 *
 * @param manager Manager whose registry is read; borrowed for the call.
 * @param line    A command line, as the text entry receives it; borrowed for the call.
 * @return The declared outputs, or std::nullopt when the line names no registered command.
 */
VN_APPFW_API std::optional<std::vector<CommandOutput>> commandOutputsForLine(const CommandManager& manager, const String& line);

VN_APPFW_NS_END

#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <cstddef>
#include <span>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>

VN_APPFW_NS_BEGIN

// What a console host answers after ONE run: the human text of a command result and the stream it belongs on. This is
// the result channel, not a query: the facts an action lists about the process are CliListing.hpp's subject.

/**
 * @brief Formats a command result as the CLI's human-readable text block.
 *
 * @details
 * - The ANSWER is commandResultText() - the renderer the GUI console panel calls too, so a declared answer reads the
 *   same words in the two hosts; only the line breaks follow each medium's width. This function adds the CLI's own
 *   chrome: when the result says nothing (its message is empty) and did not succeed, one status line, so a failure
 *   that explains itself in no words still reads as a failure in a script's log. The panel supplies its own
 *   translated sentence there instead, which is why that sentence is not part of the shared renderer.
 * - This is the HUMAN rendering; the machine one is a registered `ICommandOutputSerializer` (`--format json` prints
 *   the `JsonCommandOutputSerializer` document). `CommandResult::data()` is never part of either channel.
 *
 * @param result   Result to render.
 * @param declared Outputs the command declares; empty when it declares none.
 * @param columns  Display columns the terminal offers (`ConsoleUserIO::terminalColumns()`).
 * @return The text block, ending with a newline; empty when there is nothing to say.
 */
VN_APPFW_API String cliResultText(const CommandResult& result, std::span<const CommandOutput> declared,
                                  std::size_t columns);

/**
 * @brief Writes cliResultText() to stdout on success and to stderr otherwise.
 *
 * @details
 * - One writer for both the one-shot entry and the REPL, so the two modes cannot disagree about which stream a result
 *   belongs on or about how its declared outputs are shown.
 *
 * @param result   Result to write.
 * @param declared Outputs the command declares; empty when it declares none.
 * @param columns  Display columns the terminal offers.
 */
VN_APPFW_API void cliPrintResult(const CommandResult& result, std::span<const CommandOutput> declared,
                                 std::size_t columns);

VN_APPFW_NS_END

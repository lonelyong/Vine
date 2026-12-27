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
 * - This is the HUMAN rendering; the machine one is a registered `ICommandOutputSerializer` (the built-in
 *   `JsonCommandOutputSerializer` document). `CommandResult::data()` is never part of either channel.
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

/**
 * @brief Reports whether a name selects a built-in machine result document for standalone actions.
 *
 * @details
 * - This is the vocabulary `--result-format <name>` accepts for a declared product action, before or after its name;
 *   a pre-host action has no plugin-loaded serializer registry, so the built-in document is the one format it can
 *   select today.
 *
 * @param format Candidate format name.
 * @return true when the format is built in.
 */
VN_APPFW_API bool cliResultFormatKnown(const String& format);

/**
 * @brief Returns the built-in result format names, comma-separated, for help and refusal text.
 *
 * @return The installed names (`json`).
 */
VN_APPFW_API String cliResultFormatNames();

/**
 * @brief Serializes a standalone action result as the named built-in machine document.
 *
 * @details
 * - The document is the built-in JSON result document: `schema`, `status`, `message` and the declared outputs in
 *   declaration order. `CommandResult::data()` is never part of it.
 * - The caller validates the format through cliResultFormatKnown(); an unknown name returns an empty string.
 *
 * @param format   Built-in result format name.
 * @param result   Result to serialize.
 * @param declared Outputs the action declares; empty when it declares none.
 * @return One compact document, or empty for an unknown format.
 */
VN_APPFW_API String cliSerializeResult(const String& format, const CommandResult& result,
                                       std::span<const CommandOutput> declared);

VN_APPFW_NS_END

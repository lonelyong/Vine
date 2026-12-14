#pragma once

#include <cstddef>
#include <span>

#include <vine/String.hpp>

#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Renders a result's ANSWER - its message and every declared output - as one human text block.
 *
 * @details
 * - The message comes first, then each declared output in DECLARATION order, read by the shape the declaration
 *   states: a leaf as `name: value`; a record as `name:` followed by one `field: value` line per field; a list of
 *   records as a table whose headers are the element's field names; a list of leaves as `name:` and one item per
 *   line. A declared output the result does not carry renders nothing.
 * - A table carries NO name line: the header row is the declared field names, so the block starts with it. A name is
 *   printed only where the value cannot state its own subject - a leaf (`name: value`) and a record (`name:` plus its
 *   fields) - and an output's name is a machine identity (`rows`) that no translation reaches, so it never becomes a
 *   heading above a table that already titles itself.
 * - An empty list renders nothing, not even its header: a table of no rows is noise, and "none" is a WORD the
 *   command says in `message` (2.25 - the words stay the command's).
 * - The HOST supplies the medium's width in display columns; the renderer never guesses it (a command cannot know a
 *   console's width - 2.25). A column joins the table while it fits the budget: a short fact stays a column, and a
 *   value that does not fit (or is not a leaf) moves to an indented `field: value` line under its row. That is how a
 *   paragraph (a description) stays readable beside the short facts of the same record, without the declaration
 *   having to mark which field is long. A note line that still exceeds the width is the medium's to wrap: it carries
 *   no alignment to protect.
 * - This is the ANSWER only: a frame around it (a status sentence for a run that says nothing, a translated
 *   "failed") is the host's chrome and stays with the host, so one word of a run is never written here.
 * - Text renders one table level: a sequence inside a table cell has no text form (it is machine-only, and
 *   `CommandValue::toString()` answers empty for a sequence). No declaration in the tree has one today.
 * - The two hosts that show a result - the CLI's text writer and the GUI console panel - call THIS function, so a
 *   declared answer reads the same words in the terminal and in the panel; only the line breaks follow each medium's
 *   width.
 *
 * @param result   Result to render.
 * @param declared Outputs the command declares; empty when it declares none.
 * @param columns  Display columns the medium offers (CLI: the terminal's; GUI: the console panel's).
 * @return The block, ending with a newline; empty when there is no message and no declared output to show.
 */
VN_APPFW_API String commandResultText(const CommandResult& result, std::span<const CommandOutput> declared,
                                      std::size_t columns);

VN_APPFW_NS_END

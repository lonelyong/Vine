#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vine/String.hpp>

#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

// WHAT A TEXT MEDIUM OFFERS: display-column measurement and one width-budgeted table layout. A host that renders a
// result or a listing asks its medium for a width and passes it in; this file never invents one beyond the documented
// fallback. The cells are already text - a value's spelling belongs to its kind (CommandResultText.cpp), not here.

namespace detail {

/// The width a text medium is assumed to offer when the host cannot ask (a pipe, a file, CI): the classic terminal.
inline constexpr std::size_t kDefaultTextColumns = 80;

/// Spaces between two table columns.
inline constexpr std::size_t kTextTableGutter = 2;

/**
 * @brief One table column.
 *
 * @details
 * - `header` is the text of the header row, already in the case the caller wants (a command declaration's name is
 *   uppercased by the result renderer, a listing states its own words).
 * - `note_name` is the declared name a stacked cell is prefixed with (`description: ...`), so a value that leaves
 *   the table keeps the name it was declared under.
 * - `block` marks cells the caller has already rendered as a multi-line block (a nested shape, which text renders
 *   one level of): such a column never joins the table and its block is printed indented under the row.
 */
struct TextTableColumn
{
    std::string header;
    std::string note_name;
    bool        block{ false };
};

/// One row: the cells in declaration order, then the facts shown under the row after any stacked cell.
struct TextTableRow
{
    std::vector<std::string>                         cells;
    std::vector<std::pair<std::string, std::string>> notes;
};

/**
 * @brief Returns how many display columns a UTF-8 text occupies when printed.
 *
 * @details
 * - 2 for an East Asian wide character (the CJK blocks a table usually carries), 0 for a combining mark, 1 otherwise.
 *   A byte count would misalign every row whose text is not ASCII, which is most rows of a product's own listings.
 *
 * @param text Text to measure.
 * @return Its width in display columns.
 */
VN_APPFW_API std::size_t textDisplayWidth(std::string_view text);

/**
 * @brief Lays a table out for a medium @p width display columns wide.
 *
 * @details
 * - A column joins the table in declaration order while it fits the budget; the first eligible column is the row's
 *   identity and is always kept, even when it alone exceeds the budget (data over alignment - a narrower medium can
 *   only wrap that line). A later short column may still join after a wide one stacked, so one paragraph does not
 *   push its short neighbours out.
 * - A column whose cell holds a line break, or that is marked `block`, never joins the table.
 * - Every column that left the table is printed under its row as `note_name: value` (a block is printed as it is),
 *   followed by the row's own notes, in the order they were given. A multi-line note value keeps its lines, each
 *   indented one step further; the table itself is never wrapped or truncated.
 * - The last table column is written without padding, so no line carries trailing spaces.
 * - An empty row list renders nothing: "none" is a word the caller states in its message.
 *
 * @param columns Columns in declaration order.
 * @param rows    Rows to lay out; every row states one cell per column.
 * @param width   Display columns the medium offers.
 * @return The table text, ending with a newline; empty when there are no rows.
 */
VN_APPFW_API std::string textTable(std::span<const TextTableColumn> columns, std::span<const TextTableRow> rows,
                                   std::size_t width);

/**
 * @brief Appends one indented `name: value` fact under a row.
 *
 * @details
 * - A value holding line breaks keeps them: the first line follows the name and every later line is printed one step
 *   further in, so a multi-line value still reads as the fact's value rather than escaping the layout.
 *
 * @param out    Text to append to.
 * @param name   Fact's name.
 * @param value  Fact's text; may hold line breaks.
 * @param indent Indentation of the name line.
 */
VN_APPFW_API void appendTextNote(std::string& out, std::string_view name, std::string_view value,
                                 std::string_view indent);

} // namespace detail

VN_APPFW_NS_END

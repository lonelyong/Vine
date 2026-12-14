#include "CommandResultText.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

VN_APPFW_NS_BEGIN

namespace
{

/// Widest value a table column keeps; a longer one moves to its own line under the row.
constexpr std::size_t kMaxCellWidth = 40;

/// Spaces between two table columns.
constexpr std::size_t kGutter = 2;

/// One nesting level.
constexpr std::string_view kStep = "  ";

/**
 * @brief Returns a field name as a table header: the declaration spells it in the machine's case, the table in capitals.
 */
std::string upper(std::string text)
{
    for (char& character : text) {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    return text;
}

/**
 * @brief Returns the display columns one UTF-8 value occupies.
 *
 * @details
 * - 2 for an East Asian wide character (the CJK blocks a table usually carries), 0 for a combining mark, 1 otherwise.
 *   A byte count would misalign every row whose text is not ASCII, which is most rows of a product's own listings.
 */
std::size_t codePointWidth(std::uint32_t code_point)
{
    if (code_point >= 0x0300 && code_point <= 0x036F) {
        return 0;
    }
    if ((code_point >= 0x1100 && code_point <= 0x115F) || (code_point >= 0x2E80 && code_point <= 0xA4CF)
        || (code_point >= 0xAC00 && code_point <= 0xD7A3) || (code_point >= 0xF900 && code_point <= 0xFAFF)
        || (code_point >= 0xFE30 && code_point <= 0xFE6F) || (code_point >= 0xFF00 && code_point <= 0xFF60)
        || (code_point >= 0xFFE0 && code_point <= 0xFFE6) || (code_point >= 0x1F300 && code_point <= 0x1F64F)
        || (code_point >= 0x1F900 && code_point <= 0x1F9FF) || code_point >= 0x20000) {
        return 2;
    }
    return 1;
}

/**
 * @brief Returns how wide a UTF-8 text is when printed: a code point count, not a byte count.
 */
std::size_t displayWidth(const std::string& text)
{
    std::size_t width = 0;
    for (std::size_t index = 0; index < text.size();) {
        const auto    lead       = static_cast<unsigned char>(text[index]);
        std::uint32_t code_point = lead;
        std::size_t   length     = 1;
        if (lead >= 0xF0) {
            code_point = lead & 0x07;
            length     = 4;
        }
        else if (lead >= 0xE0) {
            code_point = lead & 0x0F;
            length     = 3;
        }
        else if (lead >= 0xC0) {
            code_point = lead & 0x1F;
            length     = 2;
        }
        for (std::size_t offset = 1; offset < length && index + offset < text.size(); ++offset) {
            code_point = (code_point << 6) | (static_cast<unsigned char>(text[index + offset]) & 0x3F);
        }
        width += codePointWidth(code_point);
        index += length;
    }
    return width;
}

/**
 * @brief Pads a cell to a column width (a cell wider than its column is left as it is).
 */
std::string padded(const std::string& text, std::size_t width)
{
    const std::size_t actual = displayWidth(text);
    if (actual >= width) {
        return text;
    }
    return text + std::string(width - actual, ' ');
}

/**
 * @brief Answers whether a value is too wide for a column, or carries its own line break.
 */
bool needsOwnLine(const std::string& text)
{
    return displayWidth(text) > kMaxCellWidth || text.find('\n') != std::string::npos;
}

void appendSequence(std::string& out, const CommandShape& shape, const std::vector<CommandValue>& items,
                    const std::string& indent);

/**
 * @brief Appends one `name: value` entry; a value that is not a leaf opens a block beneath the name.
 *
 * @details
 * - A leaf whose text holds a line break prints its lines indented instead of one long line, so a multi-line note
 *   still reads as a value of its name rather than as a paragraph that escaped the layout.
 * - A record prints one field per line and a list of records prints a table, both one step further in, which is how
 *   the same rule renders a top-level answer and a record nested in it.
 */
void appendField(std::string& out, const String& name, const CommandShape& shape, const CommandValue& value,
                 const std::string& indent)
{
    if (shape.kind == CommandShape::Kind::Leaf) {
        const std::string text = value.toString().as_std_str();
        if (text.find('\n') == std::string::npos) {
            out += indent;
            out += name.as_std_str();
            out += ": ";
            out += text;
            out += '\n';
            return;
        }

        out += indent;
        out += name.as_std_str();
        out += ":\n";
        std::size_t begin = 0;
        while (begin <= text.size()) {
            const std::size_t end = text.find('\n', begin);
            out += indent;
            out += kStep;
            out += text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
            out += '\n';
            if (end == std::string::npos) {
                break;
            }
            begin = end + 1;
        }
        return;
    }

    out += indent;
    out += name.as_std_str();
    out += ":\n";

    const std::vector<CommandValue>* items = value.listValue();
    if (items == nullptr) {
        // The result funnel refused a value that does not fit its shape; there is nothing to render here.
        return;
    }
    appendSequence(out, shape, *items, indent + std::string(kStep));
}

/**
 * @brief Appends a table: the header from the declared field names, one line per record.
 *
 * @details
 * - A column is INLINE unless one of its values needs its own line (wider than kMaxCellWidth, or multi-line) or the
 *   field is not a leaf at all. A value that leaves a column is printed as `field: value` under its own row, so a
 *   description never widens the table of short facts beside it.
 * - An empty list renders nothing at all: the command says "none" in its message, and a header without rows would be
 *   a table of nothing.
 */
void appendTable(std::string& out, const CommandShape& record, const std::vector<CommandValue>& rows,
                 const std::string& indent)
{
    if (rows.empty() || record.children.empty()) {
        return;
    }

    const std::size_t                     columns = record.children.size();
    std::vector<std::vector<std::string>> cells(rows.size(), std::vector<std::string>(columns));
    std::vector<bool>                    inline_column(columns, true);

    for (std::size_t row = 0; row < rows.size(); ++row) {
        const std::vector<CommandValue>* items = rows[row].listValue();
        if (items == nullptr || items->size() != columns) {
            inline_column.assign(columns, false);
            break;
        }
        for (std::size_t column = 0; column < columns; ++column) {
            if (record.children[column].kind != CommandShape::Kind::Leaf) {
                inline_column[column] = false;
                continue;
            }
            cells[row][column] = (*items)[column].toString().as_std_str();
            if (needsOwnLine(cells[row][column])) {
                inline_column[column] = false;
            }
        }
    }

    std::vector<std::size_t> column_indices;
    std::vector<std::size_t> widths;
    for (std::size_t column = 0; column < columns; ++column) {
        if (!inline_column[column]) {
            continue;
        }
        std::size_t width = displayWidth(upper(record.children[column].name.as_std_str()));
        for (const auto& row_cells : cells) {
            width = std::max(width, displayWidth(row_cells[column]));
        }
        column_indices.push_back(column);
        widths.push_back(width);
    }

    if (!column_indices.empty()) {
        out += indent;
        for (std::size_t slot = 0; slot < column_indices.size(); ++slot) {
            const std::string header = upper(record.children[column_indices[slot]].name.as_std_str());
            // The last column is written as it is: padding it would leave trailing spaces on every line.
            out += slot + 1 == column_indices.size() ? header : padded(header, widths[slot]);
            if (slot + 1 != column_indices.size()) {
                out.append(kGutter, ' ');
            }
        }
        out += '\n';
    }

    for (std::size_t row = 0; row < rows.size(); ++row) {
        if (!column_indices.empty()) {
            out += indent;
            for (std::size_t slot = 0; slot < column_indices.size(); ++slot) {
                const std::string& cell = cells[row][column_indices[slot]];
                out += slot + 1 == column_indices.size() ? cell : padded(cell, widths[slot]);
                if (slot + 1 != column_indices.size()) {
                    out.append(kGutter, ' ');
                }
            }
            out += '\n';
        }

        const std::vector<CommandValue>* items = rows[row].listValue();
        if (items == nullptr || items->size() != columns) {
            continue;
        }
        for (std::size_t column = 0; column < columns; ++column) {
            if (inline_column[column]) {
                continue;
            }
            appendField(out, record.children[column].name, record.children[column], (*items)[column],
                        indent + std::string(kStep));
        }
    }
}

/**
 * @brief Appends a sequence in the form its declared shape gives it: lines, fields, or a table.
 */
void appendSequence(std::string& out, const CommandShape& shape, const std::vector<CommandValue>& items,
                    const std::string& indent)
{
    switch (shape.kind) {
    case CommandShape::Kind::Leaf:
        for (const CommandValue& item : items) {
            out += indent;
            out += item.toString().as_std_str();
            out += '\n';
        }
        return;
    case CommandShape::Kind::Record:
        if (items.size() != shape.children.size()) {
            return;
        }
        for (std::size_t index = 0; index < items.size(); ++index) {
            appendField(out, shape.children[index].name, shape.children[index], items[index], indent);
        }
        return;
    case CommandShape::Kind::List:
        break;
    }

    if (shape.children.empty()) {
        return;
    }
    const CommandShape& element = shape.children.front();
    if (element.kind == CommandShape::Kind::Record) {
        appendTable(out, element, items, indent);
        return;
    }
    for (const CommandValue& item : items) {
        const std::vector<CommandValue>* nested = item.listValue();
        if (nested == nullptr) {
            out += indent;
            out += item.toString().as_std_str();
            out += '\n';
            continue;
        }
        appendSequence(out, element, *nested, indent);
    }
}

} // namespace

String commandResultText(const CommandResult& result, std::span<const CommandOutput> declared)
{
    std::string out;
    if (!result.message().empty()) {
        out += result.message().as_std_str();
        out += '\n';
    }

    // The declaration is the contract: walk IT, not the produced list, so the order is canonical and a value is read
    // with the shape the command declared for it (the same walk JsonCommandOutputSerializer does).
    for (const CommandOutput& output : declared) {
        const CommandValue* value = nullptr;
        for (const std::pair<String, CommandValue>& entry : result.outputs()) {
            if (entry.first == output.name) {
                value = &entry.second;
                break;
            }
        }
        if (value == nullptr) {
            continue;
        }

        // An empty list is not a table: its header alone would say nothing, and the command's message says "none".
        if (output.shape.kind == CommandShape::Kind::List) {
            const std::vector<CommandValue>* items = value->listValue();
            if (items == nullptr || items->empty()) {
                continue;
            }
            // A TABLE STATES ITS OWN SUBJECT: its header row is the declared field names, so the output's name (a
            // machine identity such as `rows`, which no translation reaches) is not printed above it. A leaf or a
            // record keeps its name, because that line is the only label such a value has.
            if (output.shape.children.front().kind == CommandShape::Kind::Record) {
                appendSequence(out, output.shape, *items, std::string{});
                continue;
            }
        }

        appendField(out, output.name, output.shape, *value, std::string{});
    }
    return String::fromUtf8(out);
}

VN_APPFW_NS_END

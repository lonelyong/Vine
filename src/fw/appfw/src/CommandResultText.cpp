#include "CommandResultText.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "TextTable.hpp"

VN_APPFW_NS_BEGIN

namespace
{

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

void appendSequence(std::string& out, const CommandShape& shape, const std::vector<CommandValue>& items,
                    const std::string& indent, std::size_t width);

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
                 const std::string& indent, std::size_t width)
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
    appendSequence(out, shape, *items, indent + std::string(kStep), width);
}

/**
 * @brief Appends a table: the header from the declared field names, one line per record.
 *
 * @details
 * - The host's width decides which columns fit: a short fact stays a column, and a column that does not fit (or whose
 *   value is not a leaf, which text renders one level of) prints as an indented `field: value` under its row.
 * - An empty list renders nothing at all: the command says "none" in its message, and a header without rows would be
 *   a table of nothing.
 */
void appendTable(std::string& out, const CommandShape& record, const std::vector<CommandValue>& rows,
                 const std::string& indent, std::size_t width)
{
    if (rows.empty() || record.children.empty()) {
        return;
    }

    std::vector<detail::TextTableColumn> columns;
    columns.reserve(record.children.size());
    for (const CommandShape& child : record.children) {
        detail::TextTableColumn column;
        column.header    = upper(child.name.as_std_str());
        column.note_name = child.name.as_std_str();
        column.block     = child.kind != CommandShape::Kind::Leaf;
        columns.push_back(std::move(column));
    }

    std::vector<detail::TextTableRow> text_rows;
    text_rows.reserve(rows.size());
    for (const CommandValue& row : rows) {
        const std::vector<CommandValue>* items = row.listValue();
        if (items == nullptr || items->size() != columns.size()) {
            text_rows.clear();
            break;
        }
        detail::TextTableRow text_row;
        text_row.cells.reserve(items->size());
        for (std::size_t column = 0; column < items->size(); ++column) {
            const CommandShape& child = record.children[column];
            if (child.kind == CommandShape::Kind::Leaf) {
                text_row.cells.push_back((*items)[column].toString().as_std_str());
                continue;
            }
            // A nested shape has no table form: pre-render it as the block it is, and the layout moves it under the
            // row like any other value that leaves a column.
            std::string block;
            appendField(block, child.name, child, (*items)[column], std::string{}, width);
            if (!block.empty() && block.back() == '\n') {
                block.pop_back();
            }
            text_row.cells.push_back(std::move(block));
        }
        text_rows.push_back(std::move(text_row));
    }
    if (text_rows.empty()) {
        return;
    }

    std::string table = detail::textTable(columns, text_rows, width);
    if (indent.empty()) {
        out += table;
        return;
    }
    for (std::size_t begin = 0; begin < table.size();) {
        const std::size_t end = table.find('\n', begin);
        out += indent;
        out.append(table, begin, (end == std::string::npos ? table.size() : end) - begin);
        out += '\n';
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
}

/**
 * @brief Appends a sequence in the form its declared shape gives it: lines, fields, or a table.
 */
void appendSequence(std::string& out, const CommandShape& shape, const std::vector<CommandValue>& items,
                    const std::string& indent, std::size_t width)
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
            appendField(out, shape.children[index].name, shape.children[index], items[index], indent, width);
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
        appendTable(out, element, items, indent, width);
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
        appendSequence(out, element, *nested, indent, width);
    }
}

} // namespace

String commandResultText(const CommandResult& result, std::span<const CommandOutput> declared, std::size_t width)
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
                appendSequence(out, output.shape, *items, std::string{}, width);
                continue;
            }
        }

        appendField(out, output.name, output.shape, *value, std::string{}, width);
    }
    return String::fromUtf8(out);
}

VN_APPFW_NS_END

#include "TextTable.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

VN_APPFW_NS_BEGIN

namespace detail {

namespace
{

/// One nesting level under a note.
constexpr std::string_view kNoteStep = "  ";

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
 * @brief Pads a cell to a column width (a cell wider than its column is left as it is).
 */
std::string padded(std::string_view text, std::size_t width)
{
    const std::size_t actual = textDisplayWidth(text);
    if (actual >= width) {
        return std::string(text);
    }
    std::string cell(text);
    cell.append(width - actual, ' ');
    return cell;
}

/**
 * @brief Answers whether a value carries its own line break, which no column can hold.
 */
bool holdsLineBreak(std::string_view text)
{
    return text.find('\n') != std::string_view::npos;
}

/**
 * @brief Appends every line of a pre-rendered block, each indented by @p indent.
 */
void appendBlock(std::string& out, std::string_view block, std::string_view indent)
{
    std::size_t begin = 0;
    while (begin <= block.size()) {
        const std::size_t end = block.find('\n', begin);
        out += indent;
        out.append(block.data() + begin, (end == std::string_view::npos ? block.size() : end) - begin);
        out += '\n';
        if (end == std::string_view::npos) {
            break;
        }
        begin = end + 1;
    }
}

} // namespace

std::size_t textDisplayWidth(std::string_view text)
{
    std::size_t width = 0;
    for (std::size_t index = 0; index < text.size();) {
        const auto    lead        = static_cast<unsigned char>(text[index]);
        std::uint32_t code_point  = lead;
        std::size_t   length      = 1;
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

void appendTextNote(std::string& out, std::string_view name, std::string_view value, std::string_view indent)
{
    out += indent;
    out += name;
    out += ':';
    std::size_t begin = 0;
    bool        first = true;
    while (begin <= value.size()) {
        const std::size_t end  = value.find('\n', begin);
        const std::size_t stop = end == std::string_view::npos ? value.size() : end;
        if (first) {
            out += ' ';
            first = false;
        }
        else {
            out += indent;
            out += kNoteStep;
        }
        out.append(value.data() + begin, stop - begin);
        out += '\n';
        if (end == std::string_view::npos) {
            break;
        }
        begin = end + 1;
    }
}

std::string textTable(std::span<const TextTableColumn> columns, std::span<const TextTableRow> rows, std::size_t width)
{
    std::string out;
    if (rows.empty() || columns.empty()) {
        return out;
    }

    const std::size_t        count = columns.size();
    std::vector<bool>        inline_column(count, false);
    std::vector<std::size_t> widths(count, 0);
    std::size_t              inline_count = 0;
    std::size_t              used         = 0;

    // A column joins while it fits the budget; the first eligible column is the row's identity and is always kept, so
    // a narrow medium wraps one overflowing line instead of separating a row from its name. A later short column may
    // still join after a wide one stacked.
    for (std::size_t column = 0; column < count; ++column) {
        if (columns[column].block) {
            continue;
        }
        std::size_t cell_width = textDisplayWidth(columns[column].header);
        bool        can_inline = true;
        for (const TextTableRow& row : rows) {
            const std::string& cell = row.cells[column];
            if (holdsLineBreak(cell)) {
                can_inline = false;
                break;
            }
            cell_width = std::max(cell_width, textDisplayWidth(cell));
        }
        if (!can_inline) {
            continue;
        }
        const std::size_t next = used + (inline_count == 0 ? 0 : kTextTableGutter) + cell_width;
        if (inline_count == 0 || next <= width) {
            inline_column[column] = true;
            widths[column]        = cell_width;
            used                  = next;
            ++inline_count;
        }
    }

    std::size_t written = 0;
    for (std::size_t column = 0; column < count; ++column) {
        if (!inline_column[column]) {
            continue;
        }
        ++written;
        // The last column is written as it is: padding it would leave trailing spaces on every line.
        out += written == inline_count ? columns[column].header : padded(columns[column].header, widths[column]);
        if (written != inline_count) {
            out.append(kTextTableGutter, ' ');
        }
    }
    if (inline_count != 0) {
        out += '\n';
    }

    for (const TextTableRow& row : rows) {
        written = 0;
        for (std::size_t column = 0; column < count; ++column) {
            if (!inline_column[column]) {
                continue;
            }
            ++written;
            out += written == inline_count ? row.cells[column] : padded(row.cells[column], widths[column]);
            if (written != inline_count) {
                out.append(kTextTableGutter, ' ');
            }
        }
        if (inline_count != 0) {
            out += '\n';
        }

        for (std::size_t column = 0; column < count; ++column) {
            if (inline_column[column]) {
                continue;
            }
            if (columns[column].block) {
                appendBlock(out, row.cells[column], kNoteStep);
            }
            else {
                appendTextNote(out, columns[column].note_name, row.cells[column], kNoteStep);
            }
        }
        for (const std::pair<std::string, std::string>& note : row.notes) {
            appendTextNote(out, note.first, note.second, kNoteStep);
        }
    }
    return out;
}

} // namespace detail

VN_APPFW_NS_END

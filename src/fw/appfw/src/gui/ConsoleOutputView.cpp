#include "ConsoleOutputView.hpp"

#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QTextCharFormat>
#include <QTextCursor>

#include "Convert.hpp"
#include "TextTable.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/// Output blocks kept before the oldest are dropped.
///
/// The console is a log a process may write to for days, and every line holds a block: unbounded scrollback is the
/// one place where a long-running session grows without limit. Ten thousand lines is far more than a user scrolls and
/// still a fixed cost; `QPlainTextEdit` drops the oldest block itself when the cap is reached.
constexpr int kScrollbackBlocks = 10000;

/**
 * @brief Converts a framework color to the Qt color the text format takes.
 *
 * @param c Color to convert.
 * @return The same color as a QColor.
 */
QColor toQColor(const Color& c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

/**
 * @brief Resolves the display color for a message type from a theme.
 *
 * @param theme Theme to resolve from.
 * @param type  Message type to resolve.
 * @return The color used to render that message type.
 */
QColor colorFor(const ConsoleTheme& theme, ConsoleMessageType type)
{
    switch (type) {
    case ConsoleMessageType::Command: return toQColor(theme.command);
    case ConsoleMessageType::Prompt: return toQColor(theme.prompt);
    case ConsoleMessageType::Warning: return toQColor(theme.warning);
    case ConsoleMessageType::Error: return toQColor(theme.error);
    case ConsoleMessageType::Normal: break;
    }
    return toQColor(theme.normal);
}

} // namespace

ConsoleOutputView::ConsoleOutputView(QWidget* parent)
  : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setMaximumBlockCount(kScrollbackBlocks);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
}

void ConsoleOutputView::append(ConsoleMessageType type, const String& text)
{
    QTextCharFormat fmt;
    fmt.setForeground(colorFor(theme_, type));
    if (type == ConsoleMessageType::Command || type == ConsoleMessageType::Prompt) {
        fmt.setFontWeight(QFont::Bold);
    }

    QTextCursor cursor(document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(Convert::toQString(text) + QStringLiteral("\n"), fmt);
    setTextCursor(cursor);
    ensureCursorVisible();
}

void ConsoleOutputView::setTheme(const ConsoleTheme& theme)
{
    theme_ = theme;
}

const ConsoleTheme& ConsoleOutputView::theme() const
{
    return theme_;
}

std::size_t ConsoleOutputView::columns() const
{
    const QFontMetricsF metrics(font());
    const qreal           advance = metrics.horizontalAdvance(QLatin1Char('M'));
    if (advance <= 0.0) {
        return appfw::detail::kDefaultTextColumns;
    }
    const auto columns = static_cast<std::size_t>(viewport()->width() / advance);
    return columns == 0 ? appfw::detail::kDefaultTextColumns : columns;
}

VN_APPFWGUI_NS_END

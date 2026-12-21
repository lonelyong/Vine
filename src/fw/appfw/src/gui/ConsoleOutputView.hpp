#pragma once

#include <cstddef>

#include <QPlainTextEdit>

#include <vine/String.hpp>
#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/gui/ConsoleTheme.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The console's read-only output view: semantic colors, fixed pitch and bounded scrollback.
 *
 * @details
 * - The view is fixed-pitch because the result renderer lays facts out in display columns, and only a fixed font makes
 *   a space-padded column align. The platform's fixed font is the one a terminal would use.
 * - The scrollback is bounded: the console is a log a process may write to for days, and unbounded scrollback is the one
 *   place where a long-running session grows without limit (`QPlainTextEdit` drops the oldest block at the cap).
 * - It owns the ConsoleTheme it renders with: append() resolves the message type's color from it, and columns() reports
 *   the display columns the viewport offers the layout.
 */
class ConsoleOutputView final : public QPlainTextEdit {
  public:
    /**
     * @brief Builds the view in read-only mode with the platform's fixed font and the dark theme.
     *
     * @param parent Owning widget.
     */
    explicit ConsoleOutputView(QWidget* parent = nullptr);

  public:
    /**
     * @brief Appends one message as its own block, colored and weighted by its type.
     *
     * @param type Message type to resolve the color and weight from.
     * @param text Text to append as one block.
     */
    void append(ConsoleMessageType type, const String& text);

    /**
     * @brief Sets the color scheme future appends render with.
     *
     * @param theme Color scheme to use.
     */
    void setTheme(const ConsoleTheme& theme);

    /**
     * @brief Returns the color scheme appends render with.
     *
     * @return The current color scheme.
     */
    const ConsoleTheme& theme() const;

    /**
     * @brief Reports the display columns the viewport offers the layout.
     *
     * @details
     * - The view is fixed-pitch, so one `M` advance is one cell and a CJK glyph renders two cells - the display-column
     *   width the text renderer counts.
     * - Read at append time: a scrollbar or a resized window changes the viewport, and a result is laid out for the
     *   width it lands in.
     *
     * @return Columns in the output viewport, or the documented default when it has no usable width yet.
     */
    std::size_t columns() const;

  private:
    ConsoleTheme theme_{ ConsoleTheme::dark() };
};

VN_APPFWGUI_NS_END

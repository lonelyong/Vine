#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

#include <QString>

#include <vine/String.hpp>
#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/gui/ConsolePanel.hpp>

#include "CommandCompleter.hpp"

class QLineEdit;
class QListWidget;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The console's completion: the candidate rows for the line and the VS Code-style popup that shows them.
 *
 * @details
 * - Completion fills the line and never runs anything: Tab, and a click on a suggestion in the popup, complete the
 *   candidate into the input line, while Enter runs the line as typed and never applies a suggestion - so the command
 *   that runs is always the one the user can read.
 * - The candidates are the completer's: the first word matches a command name or alias, and later words come from the
 *   declaration cached in the entry (`CommandCompleter`). This class only renders, positions and accepts what comes
 *   back.
 * - The popup is a frameless Qt::Tool window (not Qt::Popup): it does not grab the mouse, so the main window stays
 *   draggable and focused; outside clicks are closed by an application-wide event filter.
 */
class ConsoleCompletion {
  public:
    /// Invoked when a suggestion is clicked in the popup; takes the row index in the current list.
    using AcceptFn = std::function<void(int row)>;

    /**
     * @brief Builds the completion for one input line and owns the popup it shows.
     *
     * @param input Input line the popup positions under and accepted text is written into.
     */
    explicit ConsoleCompletion(QLineEdit* input);
    ~ConsoleCompletion();

    /**
     * @brief Sets the candidate commands used by completion and the popup.
     *
     * @param entries Candidate commands.
     */
    void setEntries(std::vector<ConsoleCommandEntry> entries);

    /**
     * @brief Recomputes the suggestions for the line and shows, repositions or hides the popup.
     *
     * @param line Current text of the input line.
     */
    void refresh(const String& line);

    /**
     * @brief Drops the rows and hides the popup: the two are one state, so a closed popup never leaves a stale row behind.
     */
    void dismiss();

    /**
     * @brief Reports whether the popup has candidates to offer.
     *
     * @return true while the completion is open.
     */
    bool isOpen() const;

    /**
     * @brief Moves the popup's highlighted row one step up, clamped to the first row.
     */
    void selectPrevious();

    /**
     * @brief Moves the popup's highlighted row one step down, clamped to the last row.
     */
    void selectNext();

    /**
     * @brief Accepts one row into the input line.
     *
     * @details
     * - The accepted candidate replaces the word being completed; a candidate that ends its word (a command name) is
     *   followed by a space, so the next keystroke starts its arguments.
     * - A row outside the current list is ignored.
     *
     * @param input Input line to write the accepted candidate into.
     * @param row   Row to accept.
     */
    void accept(QLineEdit* input, int row);

    /**
     * @brief Accepts the highlighted row (the first when none is highlighted).
     *
     * @param input Input line to write the accepted candidate into.
     */
    void acceptCurrent(QLineEdit* input);

    /**
     * @brief Sets the callback a click on a popup suggestion invokes.
     *
     * @param on_accept Callback taking the clicked row index.
     */
    void setAcceptHandler(AcceptFn on_accept);

  private:
    /// One row of the popup: what it displays and what accepting it puts into the line.
    struct Row {
        QString label;              ///< Text the popup displays.
        String  insert;             ///< Text replacing the word being completed; quoted when it holds a separator.
        bool    ends_word{ false }; ///< True when accepting ends the word, so the next keystroke starts its arguments.
    };

    /**
     * @brief Shows, repositions or hides the popup for the rows currently computed.
     */
    void showPopup();

    class CloseFilter;

    QLineEdit*                   input_{ nullptr };
    std::unique_ptr<QListWidget> popup_;
    std::unique_ptr<CloseFilter> close_filter_;
    std::vector<Row>             rows_;
    /// Byte offset in the line where the word being completed starts.
    std::size_t                  word_begin_{ 0 };
    CommandCompleter             completer_;
    AcceptFn                     on_accept_;
};

VN_APPFWGUI_NS_END

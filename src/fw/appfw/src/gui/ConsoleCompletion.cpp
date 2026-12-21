#include "ConsoleCompletion.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include <QCoreApplication>
#include <QEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPoint>
#include <QRect>
#include <QScreen>
#include <QWidget>

#include "Convert.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/// Rows the completion popup shows before it scrolls.
///
/// A menu taller than this covers the output it is completing for; the rest of the candidates stay one wheel step away.
constexpr int kMaxVisibleSuggestRows = 10;

/**
 * @brief The popup text of a command candidate: "source: name (aliases)  description".
 *
 * @param entry Candidate command.
 * @return The text its row displays.
 */
QString commandLabel(const ConsoleCommandEntry& entry)
{
    QString text = Convert::toQString(entry.name);
    if (!entry.source.empty()) {
        text = Convert::toQString(entry.source) + QStringLiteral(": ") + text;
    }
    if (!entry.aliases.empty()) {
        QString aliases;
        bool    first = true;
        for (const auto& alias : entry.aliases) {
            if (!first) {
                aliases += QStringLiteral(", ");
            }
            aliases += Convert::toQString(alias);
            first = false;
        }
        text += QStringLiteral(" (") + aliases + QStringLiteral(")");
    }
    if (!entry.description.empty()) {
        text += QStringLiteral("  ") + Convert::toQString(entry.description);
    }
    return text;
}

/**
 * @brief The popup text of an argument-word candidate: "text  description".
 *
 * @param suggestion Candidate word.
 * @return The text its row displays.
 */
QString wordLabel(const ConsoleWordSuggestion& suggestion)
{
    QString text = Convert::toQString(suggestion.text);
    if (!suggestion.description.empty()) {
        text += QStringLiteral("  ") + Convert::toQString(suggestion.description);
    }
    return text;
}

} // namespace

/**
 * @brief Hides the completion popup when the user presses the mouse outside it.
 *
 * A Qt::Tool window (unlike Qt::Popup) does not grab the mouse, so outside clicks are detected with an
 * application-wide event filter instead. Keys are not this filter's business: Escape is the panel's, which owns
 * the same state the filter has to keep in step with.
 */
class ConsoleCompletion::CloseFilter : public QObject {
  public:
    QListWidget*          popup{ nullptr };
    /// Invoked when the click landed outside the popup: hiding and forgetting are one state, not two.
    std::function<void()> on_closed;

  protected:
    bool eventFilter(QObject* watched, QEvent* e) override
    {
        if (popup != nullptr && popup->isVisible() && e->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (!popup->geometry().contains(me->globalPosition().toPoint())) {
                if (on_closed) {
                    on_closed();
                }
                else {
                    popup->hide();
                }
            }
        }
        return QObject::eventFilter(watched, e);
    }
};

ConsoleCompletion::ConsoleCompletion(QLineEdit* input)
  : input_(input)
{
    // VS Code-style completion popup: a frameless Qt::Tool window under the input
    // line. Unlike Qt::Popup it does not grab the mouse (the main window stays
    // draggable and focused); outside clicks are closed by an event filter.
    popup_ = std::make_unique<QListWidget>();
    popup_->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    popup_->setAttribute(Qt::WA_ShowWithoutActivating);
    popup_->setFocusPolicy(Qt::NoFocus);
    popup_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    popup_->hide();

    close_filter_           = std::make_unique<CloseFilter>();
    close_filter_->popup    = popup_.get();
    close_filter_->on_closed = [this] { dismiss(); };
    if (auto* app = QCoreApplication::instance()) {
        app->installEventFilter(close_filter_.get());
    }

    // A click accepts a candidate into the line, exactly like Tab: only Enter submits, so clicking a name in the list
    // never runs a command the user did not get to finish reading.
    QObject::connect(popup_.get(), &QListWidget::itemClicked, input_, [this](QListWidgetItem* item) {
        const int row = item != nullptr ? popup_->row(item) : -1;
        if (on_accept_) {
            on_accept_(row);
        }
    });
}

ConsoleCompletion::~ConsoleCompletion()
{
    // The popup and its filter are parentless (single owner), and the filter must leave the application before it dies.
    if (auto* core_app = QCoreApplication::instance()) {
        core_app->removeEventFilter(close_filter_.get());
    }
}

void ConsoleCompletion::setEntries(std::vector<ConsoleCommandEntry> entries)
{
    // A popup still showing rows built from the previous entry set goes away with it; the next keystroke completes
    // from the new set.
    dismiss();
    completer_.setEntries(std::move(entries));
}

void ConsoleCompletion::refresh(const String& line)
{
    rows_.clear();
    word_begin_ = 0;

    if (!line.empty()) {
        // The first word is the command name; from the first separator on, the word being typed is an argument and
        // completion comes from the command's declaration (options, choice values, paths).
        if (line.find_first_of(u8" \t") != String::npos) {
            const ConsoleWordCompletion words = completer_.completeWord(line);
            word_begin_                       = words.replace_begin;
            for (const ConsoleWordSuggestion& suggestion : words.suggestions) {
                rows_.push_back(Row{ wordLabel(suggestion), suggestion.text, false });
            }
        }
        else {
            for (const ConsoleCommandEntry* entry : completer_.completeCommand(line)) {
                rows_.push_back(Row{ commandLabel(*entry), entry->name, true });
            }
        }
    }
    showPopup();
}

void ConsoleCompletion::dismiss()
{
    rows_.clear();
    word_begin_ = 0;
    popup_->hide();
}

bool ConsoleCompletion::isOpen() const
{
    return !rows_.empty();
}

void ConsoleCompletion::selectPrevious()
{
    if (rows_.empty()) {
        return;
    }
    const int row = popup_->currentRow();
    popup_->setCurrentRow(row > 0 ? row - 1 : 0);
}

void ConsoleCompletion::selectNext()
{
    if (rows_.empty()) {
        return;
    }
    const int row  = popup_->currentRow();
    const int last = static_cast<int>(rows_.size()) - 1;
    popup_->setCurrentRow(row >= 0 && row < last ? row + 1 : row);
}

void ConsoleCompletion::accept(QLineEdit* input, int row)
{
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return;
    }

    const Row& chosen = rows_[static_cast<std::size_t>(row)];
    String     text   = Convert::fromQString(input->text());
    if (word_begin_ <= text.size()) {
        // Accepting replaces the word being typed in both cases; a command name additionally ends its word, so the
        // next keystroke starts its arguments - and the popup, now completing that word, offers the command's own
        // options. An argument word is inserted as it is (a directory keeps its trailing separator).
        text = text.substr(0, word_begin_) + chosen.insert;
        if (chosen.ends_word) {
            text += u8" ";
        }
        input->setText(Convert::toQString(text));
        input->setCursorPosition(input->text().size());
    }

    // A click on the popup must leave the keyboard on the line.
    input->setFocus();
}

void ConsoleCompletion::acceptCurrent(QLineEdit* input)
{
    accept(input, popup_->currentRow() >= 0 ? popup_->currentRow() : 0);
}

void ConsoleCompletion::setAcceptHandler(AcceptFn on_accept)
{
    on_accept_ = std::move(on_accept);
}

void ConsoleCompletion::showPopup()
{
    if (rows_.empty()) {
        // Nothing fits the line: a popup with no row would only re-open on the next keystroke.
        popup_->hide();
        return;
    }

    popup_->clear();
    for (const Row& row : rows_) {
        popup_->addItem(row.label);
    }

    popup_->setFixedWidth(std::max(input_->width(), 360));

    // The height comes from the rows' real height, not from a pixels-per-row guess: the delegate derives a row's height
    // from the font and the display's scaling, so a fixed 22-pixel assumption clips the last row (two candidates then
    // show one and a half) while a longer list only hides the clipping in its scrollbar.
    const int row_height   = popup_->sizeHintForRow(0);
    const int visible_rows = std::min(static_cast<int>(rows_.size()), kMaxVisibleSuggestRows);
    popup_->setFixedHeight(visible_rows * (row_height > 0 ? row_height : 22) + 2 * popup_->frameWidth());

    popup_->setCurrentRow(0);

    if (!popup_->isVisible()) {
        popup_->show();
        popup_->raise();
    }

    // Position the popup right below the input line; flip it above when it
    // would run off the bottom of the screen, and clamp it to the screen.
    QPoint pos = input_->mapToGlobal(QPoint(0, input_->height() + 2));
    if (QScreen* scr = input_->window() ? input_->window()->screen() : nullptr) {
        const QRect avail = scr->availableGeometry();
        if (pos.y() + popup_->height() > avail.bottom()) {
            pos.setY(input_->mapToGlobal(QPoint(0, 0)).y() - popup_->height() - 2);
        }
        pos.setX(std::clamp(pos.x(), avail.left(), avail.right() - popup_->width()));
    }
    popup_->move(pos);

    // Keep keyboard input on the command line while the popup is open.
    input_->setFocus();
}

VN_APPFWGUI_NS_END

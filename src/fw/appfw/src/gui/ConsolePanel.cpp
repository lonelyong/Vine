#include <vine/appfw/gui/ConsolePanel.hpp>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>

#include <QAction>
#include <QColor>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScreen>
#include <QStringList>
#include <QStyle>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QVBoxLayout>
#include <QWidget>

#include "CommandCompleter.hpp"
#include "CommandHistory.hpp"
#include "ControlData.hpp"
#include "Convert.hpp"
#include "GuiText.hpp"
#include "TextTable.hpp"
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

VN_APPFWGUI_NS_BEGIN

namespace
{

QColor toQColor(const Color& c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

/// Output blocks kept before the oldest are dropped.
///
/// The console is a log a process may write to for days, and every line holds a block: unbounded scrollback is the
/// one place where a long-running session grows without limit. Ten thousand lines is far more than a user scrolls and
/// still a fixed cost; `QPlainTextEdit` drops the oldest block itself when the cap is reached.
constexpr int kScrollbackBlocks = 10000;

/// Rows the completion popup shows before it scrolls.
///
/// A menu taller than this covers the output it is completing for; the rest of the candidates stay one wheel step away.
constexpr int kMaxVisibleSuggestRows = 10;

/**
 * @brief Single-line input routing Up/Down/Esc/Ctrl+O to the panel, and Tab to completion.
 */
class InputLine : public QLineEdit {
  public:
    using QLineEdit::QLineEdit;

    std::function<void()> onEscape;
    std::function<void()> onHistoryUp;
    std::function<void()> onHistoryDown;
    std::function<void()> onTab;
    std::function<void()> onBrowse;

  protected:
    /**
     * @brief Routes a plain Tab to completion before QWidget::event() turns it into focus traversal.
     *
     * @details
     * - QWidget::event() answers Tab with focusNextPrevChild() before keyPressEvent() runs, so a Tab case there
     *   only ever runs when no next widget exists. In a console line Tab is completion and must never move the
     *   focus, so it is decided here.
     * - Tab is consumed even when there is no candidate: moving the focus would answer nothing either.
     * - Shift+Tab (Key_Backtab) and Control/Alt/Meta combinations keep their platform meaning.
     *
     * @param e Event to inspect.
     * @return true when the event was handled here.
     */
    bool event(QEvent* e) override
    {
        if (e->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(e);
            if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
                if (onTab) {
                    onTab();
                }
                return true;
            }
        }
        return QLineEdit::event(e);
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        switch (e->key()) {
        case Qt::Key_Escape:
            if (onEscape) {
                onEscape();
            }
            return;
        case Qt::Key_Up:
            if (onHistoryUp) {
                onHistoryUp();
            }
            return;
        case Qt::Key_Down:
            if (onHistoryDown) {
                onHistoryDown();
            }
            return;
        default: break;
        }

        // The picker's inline button cannot take focus, so the keyboard needs its own way to it - and only while a read
        // actually offers one (onBrowse is cleared together with the button).
        if (onBrowse && e->matches(QKeySequence::Open)) {
            onBrowse();
            return;
        }

        QLineEdit::keyPressEvent(e);
    }
};

} // namespace

namespace
{

/**
 * @brief One row of the completion popup: what it displays and what accepting it puts into the line.
 */
struct CompletionRow {
    /// Text the popup displays.
    QString label;
    /// Text replacing the word being completed; already quoted when it holds a separator.
    String insert;
    /// True when accepting ends the word (a command name), so the next keystroke starts its arguments.
    bool ends_word{ false };
};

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

/**
 * @brief Hides the completion popup when the user presses the mouse outside it.
 *
 * A Qt::Tool window (unlike Qt::Popup) does not grab the mouse, so outside clicks are detected with an
 * application-wide event filter instead. Keys are not this filter's business: Escape is the panel's, which owns
 * the same state the filter has to keep in step with.
 */
class SuggestCloseFilter : public QObject {
  public:
    QListWidget* popup = nullptr;
    /// Invoked when the click landed outside the popup: hiding and forgetting are one state, not two.
    std::function<void()> onClosed;

  protected:
    bool eventFilter(QObject* watched, QEvent* e) override
    {
        if (popup != nullptr && popup->isVisible() && e->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (!popup->geometry().contains(me->globalPosition().toPoint())) {
                if (onClosed) {
                    onClosed();
                }
                else {
                    popup->hide();
                }
            }
        }
        return QObject::eventFilter(watched, e);
    }
};

} // namespace

VN_OBJECT_META_IMPL(ConsolePanel, Control)

struct ConsolePanel::Impl : public ControlData {
    /// Owning panel, used by the input handlers to trigger signals.
    ConsolePanel*   panel  = nullptr;
    QPlainTextEdit* output = nullptr;
    InputLine*      input  = nullptr;

    /// Two-pixel line under the input line, shown while the line answers a read: it marks "this line is answering
    /// something" without the panel growing a border of its own.
    QWidget* accent = nullptr;

    /// True between beginInput() and endInput(): the line answers a read, so it is not command history and offers no
    /// completion.
    bool answering = false;

    /// Picker the input line offers; kind == None while the line is a plain command line.
    ConsoleInputAction action;
    /// The inline button inside the input line (owned by the line edit through the action).
    QAction* pick_action = nullptr;

    /// VS Code-style completion popup (frameless Qt::Tool window, owned here).
    std::unique_ptr<QListWidget> suggest;
    /// Event filter closing the popup on outside clicks.
    std::unique_ptr<SuggestCloseFilter> suggest_filter;

    ConsoleTheme theme = ConsoleTheme::dark();

    /// Connection to the application theme; cancelling it is the handle's job.
    vn::Connection theme_handler_{};

    CommandHistory   history;
    CommandCompleter completer;

    /// Rows the popup shows for the line as it stands, in the completer's order; empty = nothing to offer.
    std::vector<CompletionRow> completion_rows;

    /// Byte offset in the line where the word being completed starts.
    std::size_t completion_word_begin{ 0 };

    /**
     * @brief Resolves the display color for a message type from the theme.
     *
     * @param type Message type to resolve.
     * @return The color used to render that message type.
     */
    QColor colorFor(ConsoleMessageType type) const;

    void appendFormatted(ConsoleMessageType type, const String& text);
    void onTextChanged();
    /**
     * @brief Recomputes the rows from the line and shows them.
     */
    void refreshCompletion();
    void updateSuggest();
    /**
     * @brief Drops the rows and hides the popup: the two are one state, so a closed popup never leaves a stale row behind.
     */
    void clearCompletion();
    void onEscape();
    void onReturnPressed();
    void onHistoryUp();
    void onHistoryDown();
    void onTab();
    /**
     * @brief Accepts one row into the line: it replaces the word being completed, and a candidate that ends its word is followed by a space.
     *
     * @param row Candidate to accept, in the popup's own order; a row outside the current list is ignored.
     */
    void acceptSuggestion(int row);
    /**
     * @brief Applies the stored ConsoleInputAction to the input line (button and its keyboard shortcut).
     */
    void applyInputAction();
    /**
     * @brief Shows the accent while the line answers a read and hides it otherwise.
     */
    void updateAccent();
    /**
     * @brief Opens the dialog the current action asks for and writes what was picked into the input line.
     */
    void openPicker();
    /**
     * @brief Writes picked paths into the input line: replacing it for a single answer, appending with ';' for several.
     */
    void insertPickedPaths(const std::vector<String>& paths, bool append);
    /**
     * @brief Repaints the pending underline from the current theme.
     */
    void updateAccentColor();

    ~Impl();
};

ConsolePanel::Impl::~Impl()
{
    // The popup and its filter are parentless (single owner), and the filter must leave the application before it dies.
    if (auto* core_app = QCoreApplication::instance()) {
        core_app->removeEventFilter(suggest_filter.get());
    }
}

ConsolePanel::ConsolePanel(QWidget* parent)
  : Control(new Impl(), new QWidget(parent))
{
    auto* data = dptr();
    auto* root = impl<QWidget>();

    data->panel = this;

    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    data->output = new QPlainTextEdit(root);
    data->output->setReadOnly(true);
    data->output->setMaximumBlockCount(kScrollbackBlocks);

    data->input = new InputLine(root);

    // A console is fixed-pitch: the result renderer lays facts out in display columns, and only a fixed font makes a
    // space-padded column align. The platform's fixed font is the one a terminal would use, and the input line shares
    // it so a typed command and its output start at the same column.
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    data->output->setFont(fixed);
    data->input->setFont(fixed);

    // The pending underline: it marks the input line as "answering something". Hidden by default and never visible for
    // a plain command line (see updateAccent()).
    data->accent = new QWidget(root);
    data->accent->setFixedHeight(2);
    data->accent->setAutoFillBackground(true);
    data->accent->hide();

    // VS Code-style completion popup: a frameless Qt::Tool window under the input
    // line. Unlike Qt::Popup it does not grab the mouse (the main window stays
    // draggable and focused); outside clicks are closed by an event filter.
    data->suggest = std::make_unique<QListWidget>();
    data->suggest->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    data->suggest->setAttribute(Qt::WA_ShowWithoutActivating);
    data->suggest->setFocusPolicy(Qt::NoFocus);
    data->suggest->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    data->suggest->hide();

    data->suggest_filter           = std::make_unique<SuggestCloseFilter>();
    data->suggest_filter->popup    = data->suggest.get();
    data->suggest_filter->onClosed = [data] { data->clearCompletion(); };
    if (auto* app = QCoreApplication::instance()) {
        app->installEventFilter(data->suggest_filter.get());
    }

    layout->addWidget(data->output);
    layout->addWidget(data->input);
    layout->addWidget(data->accent);

    QObject::connect(data->input, &QLineEdit::returnPressed, root, [data] { data->onReturnPressed(); });
    QObject::connect(data->input, &QLineEdit::textChanged, root, [data] { data->onTextChanged(); });
    // A click accepts a candidate into the line, exactly like Tab: only Enter submits, so clicking a name in the list
    // never runs a command the user did not get to finish reading.
    QObject::connect(data->suggest.get(), &QListWidget::itemClicked, root, [data](QListWidgetItem* item) {
        data->acceptSuggestion(item != nullptr ? data->suggest->row(item) : -1);
    });
    data->input->onEscape      = [data] { data->onEscape(); };
    data->input->onHistoryUp   = [data] { data->onHistoryUp(); };
    data->input->onHistoryDown = [data] { data->onHistoryDown(); };
    data->input->onTab         = [data] { data->onTab(); };

    // Follow the application theme for the semantic color scheme so the text
    // stays readable in both light and dark themes.
    if (auto* app = obj_cast<GuiApplication>(Application::current())) {
        data->theme_handler_ = app->theme_changed.connect([this](Theme) { applyAppTheme(); });
    }
    applyAppTheme();
}

ConsolePanel::~ConsolePanel() = default;

void ConsolePanel::append(ConsoleMessageType type, const String& text)
{
    dptr()->appendFormatted(type, text);
}

void ConsolePanel::clear()
{
    dptr()->output->clear();
}

void ConsolePanel::beginInput(const String& prompt, const String& initial_text)
{
    auto* data      = dptr();
    data->answering = true;
    data->updateAccent();

    // The completion belongs to command entry, and the line is about to hold an answer.
    data->clearCompletion();

    data->appendFormatted(ConsoleMessageType::Prompt, prompt);
    data->input->setText(Convert::toQString(initial_text));
    data->input->setFocus();
}

void ConsolePanel::endInput()
{
    auto* data      = dptr();
    data->answering = false;
    data->updateAccent();

    // The picker belongs to the read that offered it; dropping it here keeps the button from outliving its prompt.
    setInputAction(ConsoleInputAction{});
}

void ConsolePanel::clearInput()
{
    dptr()->input->clear();
}

void ConsolePanel::setInputAction(const ConsoleInputAction& action)
{
    auto* data   = dptr();
    data->action = action;
    data->applyInputAction();
}

void ConsolePanel::setCommandEntries(const std::vector<ConsoleCommandEntry>& entries)
{
    auto* data = dptr();
    // Drop the rows first: they borrow the entry set the completer is about to replace.
    data->clearCompletion();
    data->completer.setEntries(entries);
}

void ConsolePanel::setTheme(const ConsoleTheme& theme)
{
    dptr()->theme = theme;
}

const ConsoleTheme& ConsolePanel::theme() const
{
    return dptr()->theme;
}

std::size_t ConsolePanel::columns() const
{
    const auto*            data    = dptr();
    const QFontMetricsF    metrics(data->output->font());
    const qreal            advance = metrics.horizontalAdvance(QLatin1Char('M'));
    const int              viewport = data->output->viewport()->width();
    if (advance <= 0.0) {
        return appfw::detail::kDefaultTextColumns;
    }
    const auto columns = static_cast<std::size_t>(viewport / advance);
    return columns == 0 ? appfw::detail::kDefaultTextColumns : columns;
}

void ConsolePanel::applyAppTheme()
{
    auto* data = dptr();

    if (const auto* app = obj_cast<GuiApplication>(Application::current())) {
        data->theme = app->theme() == Theme::Dark ? ConsoleTheme::dark() : ConsoleTheme::light();
    }
    data->updateAccentColor();
}

void ConsolePanel::Impl::updateAccentColor()
{
    // The highlight is "this line is answering", so it takes the prompt color - the one role that already means that.
    QPalette palette = accent->palette();
    palette.setColor(QPalette::Window, toQColor(theme.prompt));
    accent->setPalette(palette);
}

void ConsolePanel::Impl::updateAccent()
{
    // The accent says "this line is answering", which beginInput()/endInput() decide; it is not the picker's shadow.
    if (answering) {
        accent->show();
    }
    else {
        accent->hide();
    }
}

void ConsolePanel::Impl::applyInputAction()
{
    const bool offered = action.kind != ConsoleInputKind::None;

    if (pick_action != nullptr) {
        input->removeAction(pick_action);
        pick_action->deleteLater();
        pick_action = nullptr;
    }
    input->onBrowse = nullptr;

    if (!offered) {
        return;
    }

    const bool directory = action.kind == ConsoleInputKind::Directory || action.kind == ConsoleInputKind::Directories;
    const bool saving    = action.kind == ConsoleInputKind::SaveFile;

    // The icon comes from the style rather than from a resource: appfw ships no icon files, and a standard icon follows
    // the platform and its palette for free.
    const QStyle::StandardPixmap pick_icon =
        directory ? QStyle::SP_DirOpenIcon : saving ? QStyle::SP_DialogSaveButton : QStyle::SP_FileIcon;
    auto* pick = new QAction(input->style()->standardIcon(pick_icon), QString(), input);
    pick->setToolTip(Convert::toQString(action.tooltip));
    QObject::connect(pick, &QAction::triggered, input, [this] { openPicker(); });

    input->addAction(pick, QLineEdit::TrailingPosition);
    pick_action     = pick;
    input->onBrowse = [this] { openPicker(); };
}

void ConsolePanel::Impl::openPicker()
{
    const ConsoleInputKind opened_for = action.kind;
    if (opened_for == ConsoleInputKind::None) {
        return;
    }

    // Where to start: the input line already points at something (the suggestion), so use it - a directory directly, a
    // file through its folder.
    const QString   typed = input->text();
    const QFileInfo typed_info(typed);
    QString         start = typed_info.isDir() ? typed : typed_info.absolutePath();
    if (start.isEmpty() || !QFileInfo::exists(start)) {
        start.clear();
    }

    const QString  filter = Convert::toQString(action.filter);
    QWidget* const parent = input->window();
    const QString  title  = opened_for == ConsoleInputKind::File        ? translate("appfw", "Choose a file")
                            : opened_for == ConsoleInputKind::Files     ? translate("appfw", "Choose files")
                            : opened_for == ConsoleInputKind::Directory ? translate("appfw", "Choose a directory")
                            : opened_for == ConsoleInputKind::SaveFile  ? translate("appfw", "Save file as")
                                                                        : translate("appfw", "Choose directories");
    QStringList    picked;

    switch (opened_for) {
    case ConsoleInputKind::File: picked.append(QFileDialog::getOpenFileName(parent, title, start, filter)); break;
    case ConsoleInputKind::SaveFile: picked.append(QFileDialog::getSaveFileName(parent, title, start, filter)); break;
    case ConsoleInputKind::Files: picked = QFileDialog::getOpenFileNames(parent, title, start, filter); break;
    case ConsoleInputKind::Directory: picked.append(QFileDialog::getExistingDirectory(parent, title, start)); break;
    case ConsoleInputKind::Directories:
    {
        // A native directory dialog cannot select several directories, so this one case has to be the Qt dialog; every
        // other case keeps the platform's own.
        QFileDialog dialog(parent, title, start);
        dialog.setFileMode(QFileDialog::Directory);
        dialog.setOption(QFileDialog::ShowDirsOnly, true);
        dialog.setOption(QFileDialog::DontUseNativeDialog, true);
        if (dialog.exec() != QDialog::Accepted) {
            break;
        }
        picked = dialog.selectedFiles();
        break;
    }
    case ConsoleInputKind::None: break;
    }

    // The dialog ran a nested event loop, and calls posted from other threads keep running inside it: the read may be
    // over by now (even replaced by an idle command line). "Is this still the kind I opened for?" is exactly the
    // question, and a stale answer is dropped rather than written into a line that no longer asks for it.
    if (action.kind != opened_for) {
        return;
    }

    std::vector<String> paths;
    paths.reserve(static_cast<std::size_t>(picked.size()));
    for (const QString& one : picked) {
        if (one.isEmpty()) {
            continue;
        }

        // The dialog hands back '/' separated paths even on Windows (that is how Qt builds them): show them the way the
        // platform writes them, since this text is what the user sees in the console line. std::filesystem reads both.
        const String text = Convert::fromQString(QDir::toNativeSeparators(one));
        if (text.find(u8';') != String::npos) {
            // ';' separates the answers of a multiple read, so a path containing it cannot be expressed in that line:
            // say so instead of quietly writing a path that would be cut in half.
            appendFormatted(ConsoleMessageType::Warning,
                            vn::appfw::translate("appfw", "The path contains ';', which cannot be expressed on this line: ") + text);
            continue;
        }
        paths.push_back(text);
    }

    if (paths.empty()) {
        return;
    }

    const bool append = action.kind == ConsoleInputKind::Files || action.kind == ConsoleInputKind::Directories;
    insertPickedPaths(paths, append);
    input->setFocus();
}

void ConsolePanel::Impl::insertPickedPaths(const std::vector<String>& paths, bool append)
{
    String joined;
    for (const String& path : paths) {
        if (!joined.empty()) {
            joined += u8";";
        }
        joined += path;
    }

    // A multiple read appends: picking twice is "two paths", isomorphic to typing "a;b". A single read replaces, because
    // two paths are not something it accepts.
    const String existing = append ? Convert::fromQString(input->text()).trimmed() : String();
    input->setText(Convert::toQString(existing.empty() ? joined : existing + u8";" + joined));
}

QColor ConsolePanel::Impl::colorFor(ConsoleMessageType type) const
{
    switch (type) {
    case ConsoleMessageType::Command: return toQColor(theme.command);
    case ConsoleMessageType::Prompt: return toQColor(theme.prompt);
    case ConsoleMessageType::Warning: return toQColor(theme.warning);
    case ConsoleMessageType::Error: return toQColor(theme.error);
    default: return toQColor(theme.normal);
    }
}

void ConsolePanel::Impl::appendFormatted(ConsoleMessageType type, const String& text)
{
    QTextCharFormat fmt;
    fmt.setForeground(colorFor(type));
    if (type == ConsoleMessageType::Command || type == ConsoleMessageType::Prompt) {
        fmt.setFontWeight(QFont::Bold);
    }

    QTextCursor cursor(output->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(Convert::toQString(text) + QStringLiteral("\n"), fmt);
    output->setTextCursor(cursor);
    output->ensureCursorVisible();
}

void ConsolePanel::Impl::clearCompletion()
{
    completion_rows.clear();
    completion_word_begin = 0;
    suggest->hide();
}

void ConsolePanel::Impl::onTextChanged()
{
    if (answering) {
        // What is typed here is an answer, so no command can start with it.
        clearCompletion();
        return;
    }
    refreshCompletion();
}

void ConsolePanel::Impl::refreshCompletion()
{
    completion_rows.clear();
    completion_word_begin = 0;

    const String current = Convert::fromQString(input->text());
    if (!current.empty()) {
        // The first word is the command name; from the first separator on, the word being typed is an argument and
        // completion comes from the command's declaration (options, choice values, paths).
        if (current.find_first_of(u8" \t") != String::npos) {
            const ConsoleWordCompletion words = completer.completeWord(current);
            completion_word_begin            = words.replace_begin;
            for (const ConsoleWordSuggestion& suggestion : words.suggestions) {
                completion_rows.push_back(CompletionRow{ wordLabel(suggestion), suggestion.text, false });
            }
        }
        else {
            for (const ConsoleCommandEntry* entry : completer.completeCommand(current)) {
                completion_rows.push_back(CompletionRow{ commandLabel(*entry), entry->name, true });
            }
        }
    }
    updateSuggest();
}

void ConsolePanel::Impl::updateSuggest()
{
    if (completion_rows.empty()) {
        // Nothing fits the line: a popup with no row would only re-open on the next keystroke.
        suggest->hide();
        return;
    }

    suggest->clear();
    for (const CompletionRow& row : completion_rows) {
        suggest->addItem(row.label);
    }

    suggest->setFixedWidth(std::max(input->width(), 360));

    // The height comes from the rows' real height, not from a pixels-per-row guess: the delegate derives a row's height
    // from the font and the display's scaling, so a fixed 22-pixel assumption clips the last row (two candidates then
    // show one and a half) while a longer list only hides the clipping in its scrollbar.
    const int row_height   = suggest->sizeHintForRow(0);
    const int visible_rows = std::min(static_cast<int>(completion_rows.size()), kMaxVisibleSuggestRows);
    suggest->setFixedHeight(visible_rows * (row_height > 0 ? row_height : 22) + 2 * suggest->frameWidth());

    suggest->setCurrentRow(0);

    if (!suggest->isVisible()) {
        suggest->show();
        suggest->raise();
    }

    // Position the popup right below the input line; flip it above when it
    // would run off the bottom of the screen, and clamp it to the screen.
    QPoint pos = input->mapToGlobal(QPoint(0, input->height() + 2));
    if (QScreen* scr = input->window() ? input->window()->screen() : nullptr) {
        const QRect avail = scr->availableGeometry();
        if (pos.y() + suggest->height() > avail.bottom()) {
            pos.setY(input->mapToGlobal(QPoint(0, 0)).y() - suggest->height() - 2);
        }
        pos.setX(std::clamp(pos.x(), avail.left(), avail.right() - suggest->width()));
    }
    suggest->move(pos);

    // Keep keyboard input on the command line while the popup is open.
    input->setFocus();
}

void ConsolePanel::Impl::onEscape()
{
    if (!completion_rows.empty()) {
        // The first Escape dismisses the completion; the next one belongs to the caller.
        clearCompletion();
        return;
    }
    panel->escape_pressed.trigger();
}

void ConsolePanel::Impl::onReturnPressed()
{
    const String text = Convert::fromQString(input->text());

    // Enter runs the line as typed: it never applies the highlighted suggestion, so the command that runs is the one
    // the user can read. Tab (or a click on the popup) is the only way a candidate enters the line.
    clearCompletion();
    input->clear();

    // An answer is not a command: recalling a typed path with Up would offer it for execution.
    if (!answering) {
        history.add(text);
    }
    panel->line_entered.trigger(text);
}

void ConsolePanel::Impl::onHistoryUp()
{
    if (!completion_rows.empty()) {
        const int row = suggest->currentRow();
        suggest->setCurrentRow(row > 0 ? row - 1 : 0);
        return;
    }
    const String current = Convert::fromQString(input->text());
    const String cmd     = history.previous(current);
    if (!cmd.empty()) {
        input->setText(Convert::toQString(cmd));
    }
}

void ConsolePanel::Impl::onHistoryDown()
{
    if (!completion_rows.empty()) {
        const int row  = suggest->currentRow();
        const int last = suggest->count() - 1;
        suggest->setCurrentRow(row >= 0 && row < last ? row + 1 : row);
        return;
    }
    const String cmd = history.next();
    input->setText(Convert::toQString(cmd));
}

void ConsolePanel::Impl::onTab()
{
    if (answering) {
        // An answer is not a command line: no word is being completed, and the key must not move the focus either.
        return;
    }
    if (input->text().isEmpty()) {
        return;
    }

    // Tab completes from the line, not from the popup: Escape or a click elsewhere may have dismissed it, and a shell
    // completes the word in front of the cursor all the same.
    if (completion_rows.empty()) {
        refreshCompletion();
    }
    if (completion_rows.empty()) {
        return;
    }

    const int row = suggest->currentRow() >= 0 ? suggest->currentRow() : 0;
    acceptSuggestion(row);
}

void ConsolePanel::Impl::acceptSuggestion(int row)
{
    if (row < 0 || row >= static_cast<int>(completion_rows.size())) {
        return;
    }

    const CompletionRow& chosen = completion_rows[static_cast<std::size_t>(row)];
    String               text   = Convert::fromQString(input->text());
    if (completion_word_begin <= text.size()) {
        // Accepting replaces the word being typed in both cases; a command name additionally ends its word, so the
        // next keystroke starts its arguments - and the popup, now completing that word, offers the command's own
        // options. An argument word is inserted as it is (a directory keeps its trailing separator).
        text = text.substr(0, completion_word_begin) + chosen.insert;
        if (chosen.ends_word) {
            text += u8" ";
        }
        input->setText(Convert::toQString(text));
        input->setCursorPosition(input->text().size());
    }

    // A click on the popup must leave the keyboard on the line.
    input->setFocus();
}

inline auto ConsolePanel::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto ConsolePanel::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

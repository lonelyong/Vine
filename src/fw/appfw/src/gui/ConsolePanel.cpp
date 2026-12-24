#include <vine/appfw/gui/ConsolePanel.hpp>

#include <cstddef>
#include <memory>
#include <utility>

#include <QAction>
#include <QColor>
#include <QFont>
#include <QLineEdit>
#include <QMenu>
#include <QPalette>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

#include "CommandHistory.hpp"
#include "ConsoleCompletion.hpp"
#include "ConsoleInputLine.hpp"
#include "ConsoleInputPicker.hpp"
#include "ConsoleOutputView.hpp"
#include "ControlData.hpp"
#include "Convert.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Converts a framework color to the Qt color the accent palette takes.
 *
 * @param c Color to convert.
 * @return The same color as a QColor.
 */
QColor toQColor(const Color& c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

/**
 * @brief Appends provider entries to a native menu, recursing into submenus.
 *
 * @param menu    Menu to append to.
 * @param entries Entries for this level, in order.
 */
void appendMenuEntries(QMenu& menu, const std::vector<ConsoleMenuEntry>& entries)
{
    for (const ConsoleMenuEntry& entry : entries) {
        if (!entry.submenu.empty()) {
            QMenu* submenu = menu.addMenu(Convert::toQString(entry.text));
            appendMenuEntries(*submenu, entry.submenu);
            continue;
        }

        QAction* action = menu.addAction(Convert::toQString(entry.text));
        if (entry.checked.has_value()) {
            action->setCheckable(true);
            action->setChecked(entry.checked.value());
        }
        if (entry.on_trigger) {
            QObject::connect(action, &QAction::triggered, &menu, [trigger = entry.on_trigger] { trigger(); });
        }
    }
}

} // namespace

VN_OBJECT_META_IMPL(ConsolePanel, Control)

struct ConsolePanel::Impl : public ControlData {
    /// Owning panel, used by the input handlers to trigger signals.
    ConsolePanel*      panel  = nullptr;
    ConsoleOutputView* output = nullptr;
    ConsoleInputLine*  input  = nullptr;

    /// Two-pixel line under the input line, shown while the line answers a read: it marks "this line is answering
    /// something" without the panel growing a border of its own.
    QWidget* accent = nullptr;

    /// True between beginInput() and endInput(): the line answers a read, so it is not command history and offers no
    /// completion.
    bool answering = false;

    /// Candidate rows and the popup that shows them; owns the completer.
    std::unique_ptr<ConsoleCompletion> completion;
    /// The picker a read may offer inside the input line.
    std::unique_ptr<ConsoleInputPicker> picker;

    /// Provider of extra entries for the output view's context menu; empty leaves built-ins only.
    std::function<std::vector<ConsoleMenuEntry>()> context_menu_provider;

    /// Connection to the application theme; cancelling it is the handle's job.
    vn::Connection theme_handler_{};

    CommandHistory history;

    void onTextChanged();
    void onEscape();
    void onReturnPressed();
    void onHistoryUp();
    void onHistoryDown();
    void onTab();
    /**
     * @brief Opens the output view's context menu at one position.
     *
     * @param pos Position in the output view's coordinates.
     */
    void showOutputContextMenu(const QPoint& pos);
    /**
     * @brief Shows the accent while the line answers a read and hides it otherwise.
     */
    void updateAccent();
    /**
     * @brief Repaints the pending underline from the current theme.
     */
    void updateAccentColor();
};

ConsolePanel::ConsolePanel(QWidget* parent)
  : Control(new Impl(), new QWidget(parent))
{
    auto* data = dptr();
    auto* root = impl<QWidget>();

    data->panel = this;

    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    data->output = new ConsoleOutputView(root);
    data->input  = new ConsoleInputLine(root);

    // The input line shares the output's fixed font so a typed command and its output start at the same column.
    data->input->setFont(data->output->font());

    // The pending underline: it marks the input line as "answering something". Hidden by default and never visible for
    // a plain command line (see updateAccent()).
    data->accent = new QWidget(root);
    data->accent->setFixedHeight(2);
    data->accent->setAutoFillBackground(true);
    data->accent->hide();

    layout->addWidget(data->output);
    layout->addWidget(data->input);
    layout->addWidget(data->accent);

    data->completion = std::make_unique<ConsoleCompletion>(data->input);
    data->completion->setAcceptHandler([data](int row) { data->completion->accept(data->input, row); });

    data->picker = std::make_unique<ConsoleInputPicker>(
        data->input, [data](ConsoleMessageType type, const String& text) { data->output->append(type, text); });

    // The output view's context menu: the standard read-only actions, Clear and caller-contributed entries. The input
    // line keeps QLineEdit's own edit menu.
    data->output->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(data->output, &QWidget::customContextMenuRequested, root,
                     [data](const QPoint& pos) { data->showOutputContextMenu(pos); });

    QObject::connect(data->input, &QLineEdit::returnPressed, root, [data] { data->onReturnPressed(); });
    QObject::connect(data->input, &QLineEdit::textChanged, root, [data] { data->onTextChanged(); });
    data->input->on_escape       = [data] { data->onEscape(); };
    data->input->on_history_up   = [data] { data->onHistoryUp(); };
    data->input->on_history_down = [data] { data->onHistoryDown(); };
    data->input->on_tab          = [data] { data->onTab(); };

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
    dptr()->output->append(type, text);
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
    data->completion->dismiss();

    data->output->append(ConsoleMessageType::Prompt, prompt);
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
    dptr()->picker->setAction(action);
}

void ConsolePanel::setCommandEntries(const std::vector<ConsoleCommandEntry>& entries)
{
    dptr()->completion->setEntries(entries);
}

void ConsolePanel::setOutputContextMenuProvider(std::function<std::vector<ConsoleMenuEntry>()> provider)
{
    dptr()->context_menu_provider = std::move(provider);
}

void ConsolePanel::setTheme(const ConsoleTheme& theme)
{
    auto* data = dptr();
    data->output->setTheme(theme);
    data->updateAccentColor();
}

const ConsoleTheme& ConsolePanel::theme() const
{
    return dptr()->output->theme();
}

std::size_t ConsolePanel::columns() const
{
    return dptr()->output->columns();
}

void ConsolePanel::applyAppTheme()
{
    auto* data = dptr();

    if (const auto* app = obj_cast<GuiApplication>(Application::current())) {
        data->output->setTheme(app->theme() == Theme::Dark ? ConsoleTheme::dark() : ConsoleTheme::light());
    }
    data->updateAccentColor();
}

void ConsolePanel::Impl::updateAccentColor()
{
    // The highlight is "this line is answering", so it takes the prompt color - the one role that already means that.
    QPalette palette = accent->palette();
    palette.setColor(QPalette::Window, toQColor(output->theme().prompt));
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

void ConsolePanel::Impl::onTextChanged()
{
    if (answering) {
        // What is typed here is an answer, so no command can start with it.
        completion->dismiss();
        return;
    }
    completion->refresh(Convert::fromQString(input->text()));
}

void ConsolePanel::Impl::onEscape()
{
    if (completion->isOpen()) {
        // The first Escape dismisses the completion; the next one belongs to the caller.
        completion->dismiss();
        return;
    }
    panel->escape_pressed.trigger();
}

void ConsolePanel::Impl::onReturnPressed()
{
    const String text = Convert::fromQString(input->text());

    // Enter runs the line as typed: it never applies the highlighted suggestion, so the command that runs is the one
    // the user can read. Tab (or a click on the popup) is the only way a candidate enters the line.
    completion->dismiss();
    input->clear();

    // An answer is not a command: recalling a typed path with Up would offer it for execution.
    if (!answering) {
        history.add(text);
    }
    panel->line_entered.trigger(text);
}

void ConsolePanel::Impl::onHistoryUp()
{
    if (completion->isOpen()) {
        completion->selectPrevious();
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
    if (completion->isOpen()) {
        completion->selectNext();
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
    if (!completion->isOpen()) {
        completion->refresh(Convert::fromQString(input->text()));
    }
    if (!completion->isOpen()) {
        return;
    }
    completion->acceptCurrent(input);
}

void ConsolePanel::Impl::showOutputContextMenu(const QPoint& pos)
{
    std::unique_ptr<QMenu> menu(output->createStandardContextMenu());
    menu->addSeparator();

    QAction* clear_action = menu->addAction(Convert::toQString(translate("appfw", "Clear")));
    QObject::connect(clear_action, &QAction::triggered, menu.get(), [panel = panel] { panel->clear(); });

    if (context_menu_provider) {
        const std::vector<ConsoleMenuEntry> entries = context_menu_provider();
        if (!entries.empty()) {
            menu->addSeparator();
            appendMenuEntries(*menu, entries);
        }
    }

    menu->exec(output->viewport()->mapToGlobal(pos));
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

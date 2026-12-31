#include <vine/appfw/gui/CommandParameterDialog.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <utility>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>

#include <vine/appfw/Document.hpp>

#include "Convert.hpp"
#include "FileDialogDirectory.hpp"
#include "GuiText.hpp"
#include "TextConstraint.hpp"
#include "WindowData.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief One built row: the parameter it edits and the widget that holds the answer.
 */
struct ParameterRow {
    const CommandParameter* parameter = nullptr; ///< Borrowed from the dialog's copy of the declaration.
    QWidget*                editor     = nullptr; ///< The field widget; owned by the form's container.
    QLineEdit*              text       = nullptr; ///< Set for a kind edited as text, a path row's inner edit included.
    QSpinBox*               spin       = nullptr; ///< Set for an integer row.
    QComboBox*              choice     = nullptr; ///< Set for a choice row, and for a named-object row the host could list.
    QPushButton*            browse     = nullptr; ///< Set for a path row: the button that opens the picker.
    bool                    has_unset  = false;   ///< Whether the drop-down offers "not set" (optional, with no default).
};

/**
 * @brief The Qt name filter for a set of extensions, or empty when there are none.
 *
 * Shares the normalization and the caption with the console picker, so a value chosen here and the same value typed
 * there describe the same accepted files (one rule, one wording).
 *
 * @param extensions Accepted extensions, in any spelling "obj" accepts.
 * @return The filter string, or an empty string when the list names no extension.
 */
QString qtFilterForExtensions(const std::vector<String>& extensions)
{
    QString joined;
    for (const String& extension : extensions) {
        QString normalized = Convert::toQString(extension).trimmed();
        while (normalized.startsWith(u'*')) {
            normalized = normalized.mid(1);
        }
        while (normalized.startsWith(u'.')) {
            normalized = normalized.mid(1);
        }
        if (normalized.isEmpty()) {
            continue;
        }
        if (!joined.isEmpty()) {
            joined += u' ';
        }
        joined += QStringLiteral("*.") + normalized;
    }
    if (joined.isEmpty()) {
        return {};
    }
    return translate("appfw", "Supported formats (") + joined + translate("appfw", ");;All files (*)");
}

/**
 * @brief The filter a path row starts with: the extensions the declaration names.
 *
 * @param parameter Parameter the row edits.
 * @return The Qt filter string, or empty when the parameter names no extension.
 */
QString initialPathFilter(const CommandParameter& parameter)
{
    return qtFilterForExtensions(parameter.extensions);
}

/**
 * @brief The text a row shows as its caption: the declaration's label, else its description, else the parameter's name.
 *
 * @details
 * - A CAPTION IS A WORD AND A DESCRIPTION A SENTENCE, so the declaration may state both: a row that showed the
 *   sentence in the label column would wrap it there instead of using it where it explains the field.
 *
 * @param parameter Parameter the row edits.
 * @return The caption.
 */
QString rowLabel(const CommandParameter& parameter)
{
    if (!parameter.label.empty()) {
        return Convert::toQString(parameter.label);
    }
    return Convert::toQString(parameter.description.empty() ? parameter.name : parameter.description);
}

/**
 * @brief Names the problem of one row, so the message says which field it is about.
 *
 * @param parameter Parameter the row edits.
 * @param problem   What is wrong with the row's value.
 * @return The two parts, separated by a colon.
 */
QString rowProblem(const CommandParameter& parameter, const QString& problem)
{
    return rowLabel(parameter) + translate("appfw", ": ") + problem;
}

/**
 * @brief The text a parameter's default writes into its row; empty when it declares none.
 *
 * @param parameter Parameter the row edits.
 * @return The canonical spelling of the default (CommandValue::toString()), or an empty string.
 */
QString defaultText(const CommandParameter& parameter)
{
    return parameter.default_value.has_value() ? Convert::toQString(parameter.default_value->toString()) : QString();
}

/**
 * @brief Builds the text field one row edits: its default as the text, its description as the placeholder.
 *
 * @details
 * - THE PLACEHOLDER CARRIES WHAT AN EMPTY FIELD MEANS, and only a row that already shows a caption has a reason to
 *   explain it: without a caption the description IS the caption, and a field would show the same sentence twice.
 *
 * @param parent    Parent widget of the field.
 * @param parameter Parameter the row edits.
 * @return The field, pre-filled from the declaration.
 */
QLineEdit* newTextEdit(QWidget* parent, const CommandParameter& parameter)
{
    auto* edit = new QLineEdit(parent);
    edit->setText(defaultText(parameter));
    if (!parameter.label.empty() && !parameter.description.empty()) {
        edit->setPlaceholderText(Convert::toQString(parameter.description));
    }
    return edit;
}

/// The smallest width a path row's picker keeps, so that row's field ends where every other row's field ends.
constexpr int kBrowseWidth = 88;

/**
 * @brief The closed integer range a spin box can enforce for a declared interval.
 *
 * @details
 * - An Integer interval's excluded end is exactly one step away, so `x > 0` becomes `x >= 1`: no rounding is invented,
 *   which is what lets the widget state the declared rule instead of approximating it.
 *
 * @param interval Declared interval.
 * @param lower    Receives the inclusive lower end; the whole `int` range when the interval is unbounded below.
 * @param upper    Receives the inclusive upper end; the whole `int` range when the interval is unbounded above.
 */
void integerRangeOf(const CommandNumberInterval& interval, int& lower, int& upper)
{
    lower = std::numeric_limits<int>::min();
    upper = std::numeric_limits<int>::max();
    const auto clampToInt = [](double value) {
        return static_cast<int>(std::clamp(value, static_cast<double>(std::numeric_limits<int>::min()),
                                           static_cast<double>(std::numeric_limits<int>::max())));
    };
    if (interval.lower.has_value()) {
        lower = clampToInt(interval.lower->value + (interval.lower->excluded ? 1.0 : 0.0));
    }
    if (interval.upper.has_value()) {
        upper = clampToInt(interval.upper->value - (interval.upper->excluded ? 1.0 : 0.0));
    }
}

/**
 * @brief The closed double range a validator can enforce for a declared interval.
 *
 * @details
 * - A double validator states a closed range only: an excluded end keeps the widget's end open and leaves the endpoint
 *   to dispatch, because a form narrows a widget only where it can say the fact exactly.
 *
 * @param interval Declared interval.
 * @param lower    Receives the inclusive lower end.
 * @param upper    Receives the inclusive upper end.
 */
void doubleRangeOf(const CommandNumberInterval& interval, double& lower, double& upper)
{
    lower = -std::numeric_limits<double>::max();
    upper = std::numeric_limits<double>::max();
    if (interval.lower.has_value() && !interval.lower->excluded) {
        lower = interval.lower->value;
    }
    if (interval.upper.has_value() && !interval.upper->excluded) {
        upper = interval.upper->value;
    }
}

/**
 * @brief Deletes every cell of the grid from `first_row` down, leaving the rows above it alone.
 *
 * @details
 * - The set selector occupies the rows above `first_row` and must survive a rebuild: changing it is what triggers the
 *   rebuild, and deleting the sender mid-signal would be a use-after-free.
 *
 * @param grid      Grid whose parameter rows are replaced.
 * @param first_row First row that belongs to the parameters.
 */
void clearRowsFrom(QGridLayout& grid, int first_row)
{
    // A row index captured first: taking items out shrinks what rowCount() reports.
    const int last_row = grid.rowCount();
    for (int row = last_row - 1; row >= first_row; --row) {
        for (int column = grid.columnCount() - 1; column >= 0; --column) {
            QLayoutItem* item = grid.itemAtPosition(row, column);
            if (item == nullptr) {
                continue;
            }
            grid.removeItem(item);
            delete item->widget();
            delete item;
        }
    }
}

/**
 * @brief Builds one path row: the text field plus the button that opens the dialog the parameter's kind and direction name.
 *
 * @details
 * - The field and the button are two widgets of the row, not one widget holding both: the form puts the field in its
 *   field column and the button in the trailing one, so this row's field ends where every other field ends.
 *
 * @param parent     Parent widget of the row.
 * @param parameter  Parameter the row edits; its kind picks the dialog, `require_existing` the save/open polarity and
 *                   its extensions the name filter.
 * @param editor     Receives the field widget to place in the form.
 * @param text       Receives the line edit the value is read from.
 * @param browse_out Receives the Browse button, so a linked choice can update its filter.
 */
void buildPathRow(QWidget* parent, const CommandParameter& parameter, QWidget*& editor, QLineEdit*& text, QPushButton*& browse_out)
{
    QLineEdit* edit = newTextEdit(parent, parameter);

    auto* browse = new QPushButton(translate("appfw", "Browse…"), parent);
    browse->setAutoDefault(false);
    browse->setMinimumWidth(kBrowseWidth);
    // The current name filter lives on the button, so a linked choice can update it after the rows are built without a
    // second structure to keep in step.
    browse->setProperty("vn_filter", initialPathFilter(parameter));

    QObject::connect(browse,
                     &QPushButton::clicked,
                     edit,
                     [edit, kind = parameter.kind, save = !parameter.require_existing, label = rowLabel(parameter), browse] {
                         const QString filter = browse->property("vn_filter").toString();
                         QString       start;
                         if (kind == CommandParameterKind::Source) {
                             // The base source prompt is the local file picker: a `file:` source already in the edit starts
                             // in its directory; any other text starts from the last remembered directory.
                             const std::optional<vn::appfw::DocumentSource> current =
                               vn::appfw::sourceFromText(Convert::fromQString(edit->text()));
                             if (current.has_value() && vn::appfw::isFileSource(*current)) {
                                 start = fileDialogPathStart(
                                   Convert::toQString(vn::String(vn::appfw::fileSourcePath(*current).u8string())));
                             }
                             else {
                                 start = fileDialogPathStart(QString());
                             }
                         }
                         else {
                             start = fileDialogPathStart(edit->text());
                         }
                         QString chosen;
                         switch (kind) {
                         case CommandParameterKind::Directory:
                             chosen = QFileDialog::getExistingDirectory(edit, label, start);
                             break;
                         case CommandParameterKind::File:
                         case CommandParameterKind::Source:
                             chosen = save ? QFileDialog::getSaveFileName(edit, label, start, filter)
                                           : QFileDialog::getOpenFileName(edit, label, start, filter);
                             break;
                         default: break;
                         }
                         if (!chosen.isEmpty()) {
                             rememberFileDialogPick(chosen);
                             if (kind == CommandParameterKind::Source) {
                                 // The base source prompt answers `fileSource(chosen)`: the edit carries its canonical
                                 // text, which is what the Source parameter's value is.
                                 const vn::String            chosen_text = Convert::fromQString(chosen);
                                 const std::filesystem::path path(chosen_text.as_std_u8str());
                                 edit->setText(Convert::toQString(vn::appfw::sourceText(vn::appfw::fileSource(path))));
                             }
                             else {
                                 edit->setText(chosen);
                             }
                         }
                     });

    editor     = edit;
    text       = edit;
    browse_out = browse;
}

/**
 * @brief Builds the row of one parameter: the widget its kind names, pre-filled from its default.
 *
 * @details
 * - A `String` that NAMES ONE OF THE TARGET'S OBJECTS is a drop-down of those names when the host supplied any, and a
 *   text field when it supplied none: a host that cannot enumerate the target asks for a name exactly as the console
 *   does, so the command's own resolution stays the one rule (`objectNames()`).
 *
 * @param parent       Parent widget of the row.
 * @param parameter    Parameter the row edits.
 * @param object_names The target's own names, offered by a `names_object` row; empty when the host names none.
 * @return The row, with the editor fields it uses set.
 */
ParameterRow buildRow(QWidget* parent, const CommandParameter& parameter, const std::vector<String>& object_names)
{
    ParameterRow row;
    row.parameter = &parameter;

    switch (parameter.kind) {
    case CommandParameterKind::String: {
        if (parameter.names_object && !object_names.empty()) {
            auto* combo = new QComboBox(parent);
            // An optional row keeps "absent" expressible, the same entry a Choice row offers: the command then applies
            // its own rule for a missing parent instead of receiving the first object in the list.
            if (!parameter.required) {
                combo->addItem(translate("appfw", "(Not set)"));
                row.has_unset = true;
            }
            for (const String& name : object_names) {
                combo->addItem(Convert::toQString(name));
            }
            // A required row starts UNCHOSEN: the declaration states no default name, and the first object of a list is
            // not a default - a form may not answer a name the user never picked. An optional row starts on "not set",
            // which is the answer that leaves the choice to the command.
            combo->setCurrentIndex(parameter.required ? -1 : 0);
            row.choice = combo;
            row.editor = combo;
            break;
        }
        auto* edit = newTextEdit(parent, parameter);
        if (parameter.constraint.has_value()) {
            if (const auto* text_constraint = std::get_if<CommandTextConstraint>(&*parameter.constraint)) {
                if (!text_constraint->pattern.empty()) {
                    const QRegularExpression pattern = detail::compileWholeTextPattern(text_constraint->pattern);
                    if (pattern.isValid()) {
                        edit->setValidator(new QRegularExpressionValidator(pattern, edit));
                    }
                }
            }
        }
        row.text   = edit;
        row.editor = edit;
        break;
    }
    case CommandParameterKind::Integer: {
        auto* spin = new QSpinBox(parent);
        int   lower = std::numeric_limits<int>::min();
        int   upper = std::numeric_limits<int>::max();
        if (parameter.constraint.has_value()) {
            if (const auto* interval = std::get_if<CommandNumberInterval>(&*parameter.constraint)) {
                integerRangeOf(*interval, lower, upper);
            }
        }
        spin->setRange(lower, upper);
        if (parameter.default_value.has_value()) {
            if (const int* number = parameter.default_value->integerValue()) {
                spin->setValue(*number);
            }
        }
        row.spin   = spin;
        row.editor = spin;
        break;
    }
    case CommandParameterKind::Double: {
        auto* edit      = new QLineEdit(parent);
        auto* validator = new QDoubleValidator(edit);
        // The validator and the reader must agree on the decimal point: the row is read with QString::toDouble(),
        // which is the "C" locale, so a locale-aware validator would refuse the very text that reader accepts.
        validator->setLocale(QLocale::c());
        validator->setNotation(QDoubleValidator::ScientificNotation);
        double lower = -std::numeric_limits<double>::max();
        double upper = std::numeric_limits<double>::max();
        if (parameter.constraint.has_value()) {
            if (const auto* interval = std::get_if<CommandNumberInterval>(&*parameter.constraint)) {
                doubleRangeOf(*interval, lower, upper);
            }
        }
        validator->setRange(lower, upper, 17);
        edit->setValidator(validator);
        edit->setText(defaultText(parameter));
        row.text   = edit;
        row.editor = edit;
        break;
    }
    case CommandParameterKind::Point3d: {
        auto* edit = new QLineEdit(parent);
        edit->setPlaceholderText(QStringLiteral("x,y,z"));
        edit->setText(defaultText(parameter));
        row.text   = edit;
        row.editor = edit;
        break;
    }
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
    case CommandParameterKind::Source: buildPathRow(parent, parameter, row.editor, row.text, row.browse); break;
    case CommandParameterKind::Choice: {
        auto* combo = new QComboBox(parent);
        // An optional choice with no default may be left unset: that entry is what keeps "absent" expressible, so
        // the command still reads std::nullopt instead of the first declared spelling.
        if (!parameter.required && !parameter.default_value.has_value()) {
            combo->addItem(translate("appfw", "(Not set)"));
            row.has_unset = true;
        }
        for (const String& choice : parameter.choices) {
            combo->addItem(Convert::toQString(choice));
        }
        if (parameter.default_value.has_value()) {
            const QString wanted = defaultText(parameter);
            const int     index  = combo->findText(wanted, Qt::MatchFixedString);
            if (index >= 0) {
                combo->setCurrentIndex(index);
            }
        }
        row.choice = combo;
        row.editor = combo;
        break;
    }
    }
    return row;
}

/**
 * @brief Reads one row back as the value it holds.
 *
 * @details
 * - An empty field answers "not provided" rather than an empty string, so an absent optional parameter keeps its
 *   meaning; a required one is refused here, because the form is the place that knows the field was left blank.
 * - The text of a number and of a point is converted into a typed value, which the arguments carry through
 *   CommandValue::toString(): what the command receives is exactly what the row showed.
 *
 * @param row      Row to read.
 * @param provided Receives whether the row holds a value at all.
 * @param value    Receives the value when the row holds one.
 * @param error    Receives the problem when the row's text cannot be read as its kind.
 * @return true when the row is readable, false when the message should be shown instead.
 */
bool readRow(const ParameterRow& row, bool& provided, CommandValue& value, QString& error)
{
    const CommandParameter& parameter = *row.parameter;
    provided                          = false;

    if (row.choice != nullptr) {
        const int index = row.choice->currentIndex();
        if (index < 0 || (row.has_unset && index == 0)) {
            if (parameter.required) {
                error = rowProblem(parameter, translate("appfw", "one option must be selected"));
                return false;
            }
            return true;
        }
        provided = true;
        value    = CommandValue(Convert::fromQString(row.choice->currentText()));
        return true;
    }

    if (row.spin != nullptr) {
        // A whole-number editor always holds a number, so an optional integer is sent with the value it shows.
        provided = true;
        value    = CommandValue(row.spin->value());
        return true;
    }

    const QString raw  = row.text != nullptr ? row.text->text() : QString();
    const QString text = raw.trimmed();
    if (text.isEmpty()) {
        if (parameter.required) {
            error = rowProblem(parameter, translate("appfw", "cannot be empty"));
            return false;
        }
        return true;
    }

    switch (parameter.kind) {
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory: {
        // Text and a path travel exactly as typed: only the emptiness check above ignores surrounding blanks.
        provided = true;
        value    = CommandValue(Convert::fromQString(raw));
        return true;
    }
    case CommandParameterKind::Source: {
        const vn::String value_text = Convert::fromQString(raw);
        if (!vn::appfw::sourceFromText(value_text).has_value()) {
            error = rowProblem(parameter, translate("appfw", "must be a source (scheme:address)"));
            return false;
        }
        provided = true;
        value    = CommandValue(value_text);
        return true;
    }
    case CommandParameterKind::Double: {
        bool         readable = false;
        const double number   = text.toDouble(&readable);
        if (!readable || !std::isfinite(number)) {
            error = rowProblem(parameter, translate("appfw", "must be a number"));
            return false;
        }
        provided = true;
        value    = CommandValue(number);
        return true;
    }
    case CommandParameterKind::Point3d: {
        const QStringList parts = text.split(u',');
        if (parts.size() != 3) {
            error = rowProblem(parameter, translate("appfw", "must be three numbers x,y,z"));
            return false;
        }
        double coordinates[3]{};
        for (int axis = 0; axis < 3; ++axis) {
            bool readable     = false;
            coordinates[axis] = parts[axis].trimmed().toDouble(&readable);
            if (!readable || !std::isfinite(coordinates[axis])) {
                error = rowProblem(parameter, translate("appfw", "must be three numbers x,y,z"));
                return false;
            }
        }
        provided = true;
        value    = CommandValue(vn::math::Point3d(coordinates[0], coordinates[1], coordinates[2]));
        return true;
    }
    default: return true;
    }
}

} // namespace

VN_OBJECT_META_IMPL(CommandParameterDialog, CommandInputForm)

struct CommandParameterDialog::Impl : public WindowData {
    std::vector<CommandParameterSet> sets;
    std::vector<ParameterRow>        rows;

    QVBoxLayout* root_layout  = nullptr; ///< The dialog's own layout: form, gap, message, buttons.
    QGridLayout* grid         = nullptr; ///< Label | editor | button, one row per parameter; the set row stays above.
    QLabel*      set_label    = nullptr; ///< The set drop-down's label; present only for several sets.
    QComboBox*   set_selector = nullptr; ///< Chosen set, when the declaration holds several.
    QLabel*      message      = nullptr; ///< The inline problem text; empty while there is none.

    int first_parameter_row = 0; ///< First grid row that belongs to the chosen set's parameters.
    int set_index           = 0; ///< Chosen set, into `sets`.

    std::optional<CommandArguments> answer;  ///< What confirm() accepted.
    AnswerHandler                   handler; ///< Whoever is waiting for this form's one answer; emptied by onFinished().
};

CommandParameterDialog::CommandParameterDialog(Window* owner)
  : CommandInputForm(new Impl(), new QDialog(owner != nullptr ? owner->impl<QWidget>() : nullptr))
{
    auto* root = impl<QDialog>();
    root->setWindowTitle(translate("appfw", "Parameters"));
    root->setMinimumWidth(440);

    auto* data             = dptr();
    data->root_layout      = new QVBoxLayout(root);
    data->root_layout->setContentsMargins(16, 16, 16, 12);
    data->root_layout->setSpacing(12);

    // Three columns, so every row shares one seam: labels end at the same x, fields start and end at the same x, and a
    // path row's Browse button sits outside the field instead of shortening both it and the rows next to it.
    data->grid = new QGridLayout();
    data->grid->setContentsMargins(0, 0, 0, 0);
    data->grid->setHorizontalSpacing(12);
    data->grid->setVerticalSpacing(8);
    data->grid->setColumnStretch(1, 1);

    // Reserved even while empty: a problem that appears must not move the fields the user is looking at.
    data->message = new QLabel(root);
    data->message->setWordWrap(true);

    // The platform's own pair: role-based, so a style that orders Cancel first keeps doing so, and a form that is one
    // dialog among many looks like the rest of the host's dialogs.
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, root);
    QObject::connect(buttons, &QDialogButtonBox::accepted, root, [this] { confirm(); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, root, [root = impl<QDialog>()] { root->reject(); });
    if (QPushButton* accept = buttons->button(QDialogButtonBox::Ok); accept != nullptr) {
        // Return answers the form, which is what a dialog with one answer means; Tab still reaches the other controls.
        accept->setDefault(true);
    }

    // The gap goes between the form and its message, so a taller dialog grows in the middle instead of pulling the
    // rows of the form apart.
    data->root_layout->addLayout(data->grid);
    data->root_layout->addStretch(1);
    data->root_layout->addWidget(data->message);
    data->root_layout->addWidget(buttons);

    // OK, Cancel and the title bar's close button all end the same way. One finish path means the caller's handler is
    // invoked once whichever way the user leaves the form, and a close triggered by the collector cannot answer twice.
    QObject::connect(root, &QDialog::finished, root, [this](int result) { onFinished(result); });
}

CommandParameterDialog::~CommandParameterDialog()
{
    // d is released by UIElement.
}

void CommandParameterDialog::setDeclaration(const String& title, std::vector<CommandParameterSet> sets)
{
    Impl* data = dptr();

    // A declaration replaces the one before it: drop those rows first, so the selector below lands on an empty grid
    // instead of on top of the form it is replacing.
    clearRowsFrom(*data->grid, data->set_selector != nullptr ? 1 : 0);
    data->rows.clear();
    data->message->clear();

    data->sets = std::move(sets);
    data->answer.reset();
    data->set_index = 0;
    // A call with no discriminant uses the default set; with none marked, the first set is the only candidate.
    for (std::size_t index = 0; index < data->sets.size(); ++index) {
        if (data->sets[index].is_default) {
            data->set_index = static_cast<int>(index);
            break;
        }
    }

    auto* root = impl<QDialog>();
    root->setWindowTitle(title.empty() ? translate("appfw", "Parameters") : Convert::toQString(title));

    // The spelling drop-down outlives the rows: changing it is what triggers a rebuild, so it must not be one of the
    // widgets the rebuild deletes. It owns row 0 when it exists, and the parameters start below it.
    if (data->sets.size() > 1) {
        if (data->set_selector == nullptr) {
            data->set_label = new QLabel(translate("appfw", "Parameter set"), root);
            data->set_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

            data->set_selector = new QComboBox(root);
            data->grid->addWidget(data->set_label, 0, 0);
            // The drop-down ends where the fields end: it is one more row of the same form, not a wider banner.
            data->grid->addWidget(data->set_selector, 0, 1);

            QObject::connect(data->set_selector, &QComboBox::currentIndexChanged, root, [this](int index) {
                Impl* current = dptr();
                if (index >= 0 && index < static_cast<int>(current->sets.size()) && index != current->set_index) {
                    current->set_index = index;
                    rebuild();
                }
            });
        }
        const QSignalBlocker guard(data->set_selector);
        data->set_selector->clear();
        for (const CommandParameterSet& set : data->sets) {
            data->set_selector->addItem(Convert::toQString(set.name));
        }
        data->set_selector->setCurrentIndex(data->set_index);
    }
    else if (data->set_selector != nullptr) {
        data->grid->removeWidget(data->set_selector);
        data->grid->removeWidget(data->set_label);
        delete data->set_selector;
        delete data->set_label;
        data->set_selector = nullptr;
        data->set_label    = nullptr;
    }

    data->first_parameter_row = data->set_selector != nullptr ? 1 : 0;
    rebuild();
}

std::vector<vn::String> CommandParameterDialog::objectNames() const
{
    // A host that knows no target names asks for the value as text, which is what the console does with the same
    // declaration; a product overrides this to enumerate the open document's objects.
    return {};
}

void CommandParameterDialog::askModeless(AnswerHandler handler)
{
    Impl* data = dptr();
    data->handler = std::move(handler);
    data->answer.reset();
    if (data->sets.empty()) {
        // Nothing to ask, but the caller still needs an answer so the no-parameter command runs.
        data->answer = CommandArguments{};
        impl<QDialog>()->accept();
        return;
    }
    show();
}

void CommandParameterDialog::onFinished(int result)
{
    Impl*                           data    = dptr();
    AnswerHandler                   handler = std::exchange(data->handler, AnswerHandler{});
    std::optional<CommandArguments> answer;
    if (result == QDialog::Accepted) {
        answer = data->answer;
    }
    data->answer.reset();

    // The handler may resume a waiter that closes this form in turn. Taking the handler first makes that re-entry a
    // no-op instead of a second answer.
    if (handler) {
        handler(std::move(answer));
    }
}

void CommandParameterDialog::rebuild()
{
    Impl* data = dptr();

    clearRowsFrom(*data->grid, data->first_parameter_row);
    data->rows.clear();
    data->message->clear();

    if (!data->sets.empty()) {
        auto*                      root = impl<QDialog>();
        const CommandParameterSet& set  = data->sets[static_cast<std::size_t>(data->set_index)];

        // ONE ANSWER PER REBUILD: every row of this set sees the same list, read while the rows are built - a form lives
        // for one read, so the names describe the target as it is now and are never cached across reads.
        std::vector<String> object_names;
        for (const CommandParameter& parameter : set.parameters) {
            if (parameter.names_object) {
                object_names = objectNames();
                break;
            }
        }

        data->rows.reserve(set.parameters.size());
        int row_index = data->first_parameter_row;
        for (const CommandParameter& parameter : set.parameters) {
            const ParameterRow row = buildRow(root, parameter, object_names);

            // Right-aligned labels against a growing field column: the platform style decides the font and the
            // spacing, and the seam between the two columns is what makes a form readable at a glance.
            auto* label = new QLabel(rowLabel(parameter), root);
            label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

            // Every kind of field carries the declaration's sentence as its tooltip: a placeholder explains only an
            // empty text field, while a number, a drop-down or a path row still needs the unit or the choices
            // explained on hover.
            if (!parameter.description.empty()) {
                const QString description = Convert::toQString(parameter.description);
                label->setToolTip(description);
                row.editor->setToolTip(description);
                if (row.browse != nullptr) {
                    row.browse->setToolTip(description);
                }
            }

            data->grid->addWidget(label, row_index, 0);
            data->grid->addWidget(row.editor, row_index, 1);
            if (row.browse != nullptr) {
                data->grid->addWidget(row.browse, row_index, 2);
            }

            data->rows.push_back(row);
            ++row_index;
        }
    }
}

void CommandParameterDialog::confirm()
{
    Impl* data = dptr();
    if (data->sets.empty()) {
        impl<QDialog>()->accept();
        return;
    }

    const CommandParameterSet& set = data->sets[static_cast<std::size_t>(data->set_index)];

    std::vector<String> tokens;
    if (!set.is_default && !set.name.empty()) {
        tokens.push_back(set.name);
    }

    for (const ParameterRow& row : data->rows) {
        bool         provided = false;
        CommandValue value;
        QString      error;
        if (!readRow(row, provided, value, error)) {
            data->message->setText(error);
            // The message names the field; put the caret there too, so the answer is one keystroke away.
            if (row.text != nullptr) {
                row.text->setFocus();
            }
            else if (row.choice != nullptr) {
                row.choice->setFocus();
            }
            else if (row.spin != nullptr) {
                row.spin->setFocus();
            }
            return;
        }
        if (!provided) {
            continue;
        }
        tokens.push_back(String(u8"--") + row.parameter->name);
        tokens.push_back(value.toString());
    }

    data->message->clear();
    data->answer = CommandArguments(std::move(tokens));
    impl<QDialog>()->accept();
}

inline auto CommandParameterDialog::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto CommandParameterDialog::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

#include "AddLinkForm.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>

#include <robotstudio/kit/Chain.hpp>

#include "DeviceDocument.hpp"
#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief Returns the declared parameter with this name, from the request's default (or only) set.
 *
 * @param request The ask whose declaration is searched; borrowed.
 * @param name    Parameter name to find.
 * @return The parameter, or null when the request does not name it - which is not an error: the request says what to
 *         ASK, and a call that already carries a parameter is asked for the rest only.
 */
const vn::appfw::CommandParameter* findParameter(const vn::appfw::CommandInputRequest& request, const char8_t* name)
{
    const vn::String wanted(name);
    const auto       find_in = [&wanted](const vn::appfw::CommandParameterSet& set) -> const vn::appfw::CommandParameter* {
        for (const vn::appfw::CommandParameter& parameter : set.parameters) {
            if (parameter.name == wanted) {
                return &parameter;
            }
        }
        return nullptr;
    };

    // The default set first: one command's declaration repeats a name across its sets, and the default one is the
    // spelling a call without a discriminant uses.
    for (const vn::appfw::CommandParameterSet& set : request.sets) {
        if (set.is_default) {
            if (const vn::appfw::CommandParameter* found = find_in(set); found != nullptr) {
                return found;
            }
        }
    }
    for (const vn::appfw::CommandParameterSet& set : request.sets) {
        if (const vn::appfw::CommandParameter* found = find_in(set); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/**
 * @brief The row caption of one parameter: its declared description, else its name.
 *
 * @param parameter The declared parameter, or null.
 * @param fallback  Text to show when the parameter is absent (its own name, spelled by the caller).
 * @return The caption.
 */
QString rowCaption(const vn::appfw::CommandParameter* parameter, const char8_t* fallback)
{
    if (parameter != nullptr && !parameter->description.empty()) {
        return productText(parameter->description);
    }
    return productText(vn::String(fallback));
}

} // namespace

VN_OBJECT_META_IMPL(AddLinkForm, vn::appfw::gui::CommandInputForm)

struct AddLinkForm::Impl {
    QLineEdit*   name_edit{ nullptr };     ///< The new link's name; present only when the request asks for it.
    QComboBox*   parent_combo{ nullptr }; ///< The parent: index 0 is "the command's own rule", further entries the links.
    QComboBox*   joint_combo{ nullptr };  ///< The joint kind, from the declaration's choices and default.
    QLabel*      message{ nullptr };      ///< The inline problem text; empty while there is none.

    /// Which rows exist, and therefore which tokens the answer carries: the REQUEST decides, not the declaration.
    bool asks_name{ false };
    bool asks_parent{ false };
    bool asks_joint{ false };

    AnswerHandler                   handler; ///< Whoever waits for the one answer; emptied by onFinished().
    std::optional<vn::appfw::CommandArguments> answer; ///< What confirm() accepted.
};

AddLinkForm::AddLinkForm(const vn::appfw::CommandInputRequest& request)
  : CommandInputForm(new QDialog(nullptr))
  , d(std::make_unique<Impl>())
{
    auto* dialog = impl<QDialog>();
    dialog->setWindowTitle(productText(request.title));
    dialog->setMinimumWidth(460);

    auto* root = new QVBoxLayout(dialog);
    root->setContentsMargins(14, 14, 14, 12);
    root->setSpacing(10);

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);

    // The request says what to ASK, and the console dispatcher asks only for the parameters a call still lacks. A row
    // built for a parameter nobody asked about would either send a second `--name` or refuse a blank field the call
    // already filled, so a row exists only for a parameter the request names (C16). The pointers stay in this
    // constructor - the request borrows its declaration - so only the flags below are kept.
    const vn::appfw::CommandParameter* name_parameter   = findParameter(request, u8"name");
    const vn::appfw::CommandParameter* parent_parameter = findParameter(request, u8"parent");
    const vn::appfw::CommandParameter* joint_parameter  = findParameter(request, u8"joint");

    const auto addRow = [dialog, grid](int row, const QString& caption, QWidget* field) {
        auto* label = new QLabel(caption, dialog);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(label, row, 0);
        grid->addWidget(field, row, 1);
    };

    int row = 0;
    if (name_parameter != nullptr) {
        d->asks_name = true;
        d->name_edit = new QLineEdit(dialog);
        addRow(row++, rowCaption(name_parameter, u8"name"), d->name_edit);
    }

    if (parent_parameter != nullptr) {
        d->asks_parent  = true;
        d->parent_combo = new QComboBox(dialog);

        // The parent's first row NAMES the command's own rule and sends nothing: "the selected link, else the base link"
        // is the command's rule (kit::addLink), so the form presents it rather than re-deriving it (2.6, 6.5).
        d->parent_combo->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Selected link, else the base link")));
        if (auto* document = dynamic_cast<DeviceDocument*>(request.target.document); document != nullptr) {
            if (auto* device = document->device(); device != nullptr) {
                const auto links = device->links();
                for (const robotstudio::kit::ChainLink& entry : robotstudio::kit::deviceChain(*device)) {
                    if (entry.link_index < links.size() && links[entry.link_index] != nullptr) {
                        d->parent_combo->addItem(productText(links[entry.link_index]->name()));
                    }
                }
            }
        }
        addRow(row++, rowCaption(parent_parameter, u8"parent"), d->parent_combo);
    }

    if (joint_parameter != nullptr) {
        d->asks_joint  = true;
        d->joint_combo = new QComboBox(dialog);

        // The joint choices are the declaration's own: a form that hard-coded them would be a second grammar.
        if (!joint_parameter->choices.empty()) {
            for (const vn::String& choice : joint_parameter->choices) {
                d->joint_combo->addItem(productText(choice));
            }
        }
        else {
            for (const char8_t* choice : { u8"fixed", u8"revolute", u8"prismatic" }) {
                d->joint_combo->addItem(productText(vn::String(choice)));
            }
        }
        if (joint_parameter->default_value.has_value()) {
            const QString wanted = productText(joint_parameter->default_value->toString());
            if (const int index = d->joint_combo->findText(wanted, Qt::MatchFixedString); index >= 0) {
                d->joint_combo->setCurrentIndex(index);
            }
        }
        addRow(row++, rowCaption(joint_parameter, u8"joint"), d->joint_combo);
    }

    d->message = new QLabel(dialog);
    d->message->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, [this] { confirm(); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, [dialog] { dialog->reject(); });

    root->addLayout(grid);
    root->addStretch(1);
    root->addWidget(d->message);
    root->addWidget(buttons);

    // OK, Cancel and the title bar's close button end the same way, so the caller's handler runs once whatever happens.
    QObject::connect(dialog, &QDialog::finished, dialog, [this](int result) { onFinished(result); });
}

AddLinkForm::~AddLinkForm() = default;

void AddLinkForm::askModeless(AnswerHandler handler)
{
    d->handler = std::move(handler);
    d->answer.reset();

    // Nothing this form presents was asked for: answer the empty call, the same answer the generated form gives an
    // empty declaration, instead of showing fields nobody asked about.
    if (!d->asks_name && !d->asks_parent && !d->asks_joint) {
        d->answer = vn::appfw::CommandArguments{};
        impl<QDialog>()->accept();
        return;
    }
    show();
}

void AddLinkForm::confirm()
{
    std::vector<vn::String> tokens;

    // Only what a row showed, in declaration order: an absent parameter stays absent and the declaration's default or
    // the command's own rule supplies it (C16).
    if (d->asks_name) {
        const QString name = d->name_edit->text().trimmed();
        if (name.isEmpty()) {
            // The one check a form makes itself: a required field left blank. Everything else is dispatch's to validate.
            d->message->setText(productText(vn::appfw::translate(u8"robotstudio", u8"A link name is required.")));
            d->name_edit->setFocus();
            return;
        }
        tokens.push_back(vn::String(u8"--name"));
        tokens.push_back(commandText(name));
    }

    // Index 0 is the rule, not a link: sending nothing lets the command pick "the selected link, else the base link".
    if (d->asks_parent && d->parent_combo->currentIndex() > 0) {
        tokens.push_back(vn::String(u8"--parent"));
        tokens.push_back(commandText(d->parent_combo->currentText()));
    }

    if (d->asks_joint) {
        tokens.push_back(vn::String(u8"--joint"));
        tokens.push_back(commandText(d->joint_combo->currentText()));
    }

    d->message->clear();
    d->answer = vn::appfw::CommandArguments(std::move(tokens));
    impl<QDialog>()->accept();
}

void AddLinkForm::onFinished(int result)
{
    AnswerHandler                   handler = std::exchange(d->handler, AnswerHandler{});
    std::optional<vn::appfw::CommandArguments> answer;
    if (result == QDialog::Accepted) {
        answer = d->answer;
    }
    d->answer.reset();

    // Taking the handler first makes a re-entry (the collector closing this form from the answer) a no-op instead of a
    // second answer.
    if (handler) {
        handler(std::move(answer));
    }
}

} // namespace robotstudio

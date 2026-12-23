#include "CreateDocumentForm.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QAbstractItemView>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPalette>
#include <QPushButton>
#include <QSize>
#include <QStyle>
#include <QVBoxLayout>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

namespace vn::app_shell
{

namespace
{

/**
 * @brief Converts a framework UTF-8 string to Qt text.
 *
 * @param text Framework string.
 * @return The same text as a QString.
 */
QString toQString(const String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief Resolves the widget that owns the dialog: the current main window, or null when there is none.
 *
 * @return Parent widget for the QDialog, or nullptr.
 */
QWidget* dialogParent()
{
    auto* window = vn::appfw::gui::MainWindow::current();
    return window != nullptr ? window->impl<QWidget>() : nullptr;
}

/**
 * @brief Whether `create(type_id)` can build @p type with no creation value.
 *
 * @details A type with no create factory cannot be made at all; a type whose creation declares a required parameter
 *          cannot be built by the "defaults" form the command calls, so neither is offered by the picker.
 *
 * @param type Registered type facts to judge.
 * @return true when the command would be able to create a document of this type.
 */
bool creatableWithDefaults(const vn::appfw::DocumentTypeInfo& type)
{
    if (!type.can_create) {
        return false;
    }
    for (const vn::appfw::CommandParameter& parameter : type.creation.parameters) {
        if (parameter.required) {
            return false;
        }
    }
    return true;
}

/**
 * @brief The icon a type is offered with: its own inline SVG when it renders, else the shell's generic document icon.
 *
 * @param type   Registered type facts whose `icon` is the type's own inline SVG (may be empty).
 * @param widget Widget whose style supplies the last-resort standard icon.
 * @return The icon to draw in the picker row.
 */
QIcon typeIcon(const vn::appfw::DocumentTypeInfo& type, QWidget* widget)
{
    if (!type.icon.empty()) {
        const vn::appfw::gui::Icon icon = vn::appfw::gui::Icon::fromSvg(type.icon);
        if (!icon.isNull()) {
            return icon.value();
        }
    }
    QIcon fallback(QStringLiteral(":/icons/new_document.svg"));
    if (fallback.isNull() && widget != nullptr) {
        fallback = widget->style()->standardIcon(QStyle::SP_FileIcon);
    }
    return fallback;
}

} // namespace

VN_OBJECT_META_IMPL(CreateDocumentForm, vn::appfw::gui::CommandInputForm)

struct CreateDocumentForm::Impl {
    std::vector<vn::appfw::DocumentTypeInfo> types; ///< Creatable types in registry order; row i names types[i].
    QListWidget*                             list{ nullptr };        ///< The type list; null when there is none.
    QLabel*                                  description{ nullptr }; ///< The selected type's description.
    std::optional<vn::appfw::CommandArguments> answer;               ///< What confirm accepted.
    AnswerHandler                              handler;             ///< Whoever waits for this form's one answer.
};

CreateDocumentForm::CreateDocumentForm(vn::appfw::DocumentManager& documents, const vn::String& title)
  : CommandInputForm(new QDialog(dialogParent()))
  , d(std::make_unique<Impl>())
{
    auto* root = impl<QDialog>();
    root->setWindowTitle(toQString(title.empty() ? vn::appfw::translate("app_shell", "New document") : title));
    root->setMinimumWidth(460);

    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(10);

    // THE LIST IS READ ONCE while the form is built: a form lives for one read, so the candidates describe the
    // registry as it is now (the same rule the Open page follows when it rebuilds from `types()`).
    for (const vn::appfw::DocumentTypeInfo& type : documents.types()) {
        if (creatableWithDefaults(type)) {
            d->types.push_back(type);
        }
    }

    auto* header = new QHBoxLayout();
    header->setSpacing(8);

    auto* badge = new QLabel(root);
    badge->setPixmap(QIcon(QStringLiteral(":/icons/new_document.svg")).pixmap(22, 22));
    header->addWidget(badge);

    auto* heading = new QLabel(toQString(vn::appfw::translate("app_shell", "Choose a document type")), root);
    QFont heading_font = heading->font();
    heading_font.setBold(true);
    if (heading_font.pointSizeF() > 0.0) {
        heading_font.setPointSizeF(heading_font.pointSizeF() * 1.15);
    }
    heading->setFont(heading_font);
    header->addWidget(heading, 1);
    layout->addLayout(header);

    if (d->types.empty()) {
        auto* empty =
          new QLabel(toQString(vn::appfw::translate("app_shell", "This application has no document type that can be created.")), root);
        empty->setWordWrap(true);
        empty->setAlignment(Qt::AlignCenter);
        empty->setMinimumHeight(96);
        QPalette muted = empty->palette();
        muted.setColor(QPalette::WindowText, muted.color(QPalette::PlaceholderText));
        empty->setPalette(muted);
        layout->addWidget(empty, 1);
    }
    else {
        d->list = new QListWidget(root);
        d->list->setIconSize(QSize(32, 32));
        d->list->setSelectionMode(QAbstractItemView::SingleSelection);
        d->list->setSelectionBehavior(QAbstractItemView::SelectRows);
        d->list->setUniformItemSizes(true);
        d->list->setFrameShape(QFrame::StyledPanel);
        const int rows = static_cast<int>(d->types.size());
        d->list->setMinimumHeight(std::min(rows, 6) * 52 + 10);

        for (int index = 0; index < rows; ++index) {
            const vn::appfw::DocumentTypeInfo& type = d->types[static_cast<std::size_t>(index)];
            auto* item = new QListWidgetItem(toQString(type.display_name.empty() ? type.type_id : type.display_name), d->list);
            item->setIcon(typeIcon(type, root));
            item->setData(Qt::UserRole, index);
            item->setSizeHint(QSize(0, 48));
            if (!type.description.empty()) {
                item->setToolTip(toQString(type.description));
            }
        }

        d->description = new QLabel(root);
        d->description->setWordWrap(true);
        d->description->setMinimumHeight(d->description->fontMetrics().lineSpacing() * 2);
        QPalette muted = d->description->palette();
        muted.setColor(QPalette::WindowText, muted.color(QPalette::PlaceholderText));
        d->description->setPalette(muted);

        layout->addWidget(d->list, 1);
        layout->addWidget(d->description);

        QObject::connect(d->list, &QListWidget::currentItemChanged, root, [this](QListWidgetItem* current, QListWidgetItem*) {
            Impl* data = d.get();
            const int index = current != nullptr ? current->data(Qt::UserRole).toInt() : -1;
            if (index >= 0 && index < static_cast<int>(data->types.size())) {
                data->description->setText(toQString(data->types[static_cast<std::size_t>(index)].description));
            }
            else {
                data->description->clear();
            }
        });
        d->list->setCurrentRow(0);
    }

    auto confirm = [this] {
        Impl* data = d.get();
        if (data->list == nullptr) {
            return;
        }
        QListWidgetItem* item = data->list->currentItem();
        if (item == nullptr) {
            return;
        }
        const int index = item->data(Qt::UserRole).toInt();
        if (index < 0 || index >= static_cast<int>(data->types.size())) {
            return;
        }
        std::vector<vn::String> tokens{ vn::String(u8"--type"), data->types[static_cast<std::size_t>(index)].type_id };
        data->answer = vn::appfw::CommandArguments(std::move(tokens));
        impl<QDialog>()->accept();
    };

    if (d->list != nullptr) {
        QObject::connect(d->list, &QListWidget::itemDoubleClicked, root, confirm);
        QObject::connect(d->list, &QListWidget::itemActivated, root, confirm);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, root);
    QObject::connect(buttons, &QDialogButtonBox::accepted, root, confirm);
    QObject::connect(buttons, &QDialogButtonBox::rejected, root, [root] { root->reject(); });
    if (QPushButton* create_button = buttons->button(QDialogButtonBox::Ok); create_button != nullptr) {
        create_button->setText(toQString(vn::appfw::translate("app_shell", "Create")));
        create_button->setDefault(true);
        create_button->setEnabled(d->list != nullptr);
    }
    layout->addWidget(buttons);

    QObject::connect(root, &QDialog::finished, root, [this](int result) {
        Impl* data = d.get();
        AnswerHandler handler = std::exchange(data->handler, AnswerHandler{});
        std::optional<vn::appfw::CommandArguments> answer;
        if (result == QDialog::Accepted) {
            answer = std::move(data->answer);
        }
        data->answer.reset();
        if (handler) {
            handler(std::move(answer));
        }
    });
}

CreateDocumentForm::~CreateDocumentForm() = default;

void CreateDocumentForm::askModeless(AnswerHandler handler)
{
    d->handler = std::move(handler);
    d->answer.reset();
    show();
}

} // namespace vn::app_shell

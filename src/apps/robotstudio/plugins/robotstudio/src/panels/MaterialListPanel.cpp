#include "MaterialListPanel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

#include <QAction>
#include <QColor>
#include <QColorDialog>
#include <QGridLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/models/ColorMaterial.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "MaterialSwatch.hpp"
#include "PanelBase.hpp"
#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The screen colour one library entry draws with, or nothing for an entry whose material is another kind.
 *
 * @details
 * - ONE SPELLING FOR A MATERIAL'S COLOUR: the row's swatch, the fields a selection loads and the Apply gate all ask
 *   this question, so a colour material is recognised in one place instead of three `dynamic_cast`s (`G1`, `G6`).
 * - A null material object and a non-colour material both answer nothing; the caller that draws the row separates
 *   them because only the second states "not a colour material" (`P12`).
 *
 * @param entry The library entry.
 * @return The colour the entry states, or nothing.
 */
std::optional<QColor> entryColor(const vn::robotics::workcell::DeviceMaterial& entry)
{
    if (const auto* color = dynamic_cast<const vn::models::ColorMaterial*>(entry.material.get()); color != nullptr) {
        return screenColor(color->color());
    }
    return std::nullopt;
}

} // namespace

MaterialListPanel::MaterialListPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());
    root->setContentsMargins(0, 0, 0, 0);

    list_ = new QTreeWidget(impl<QWidget>());
    list_->setColumnCount(2);
    list_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Material")),
                             productText(vn::appfw::translate(u8"robotstudio", u8"Used by")) });
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    root->addWidget(list_, 1);

    auto* form = new QWidget(impl<QWidget>());
    auto* grid = new QGridLayout(form);
    grid->setContentsMargins(8, 8, 8, 8);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(6);

    name_ = new QLineEdit(form);
    grid->addWidget(new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"Name")), form), 0, 0, Qt::AlignRight);
    grid->addWidget(name_, 0, 1, 1, 4);

    add_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Add")), form);
    grid->addWidget(add_, 0, 5);

    const auto make_channel = [form, grid](int column, const char* prefix, QSpinBox*& box) {
        box = new QSpinBox(form);
        box->setRange(0, 255);
        box->setValue(255);
        box->setPrefix(QString::fromLatin1(prefix));
        grid->addWidget(box, 1, column);
    };
    make_channel(1, "R ", red_);
    make_channel(2, "G ", green_);
    make_channel(3, "B ", blue_);
    make_channel(4, "A ", alpha_);

    apply_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply colour")), form);
    grid->addWidget(apply_, 1, 5);
    remove_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Remove")), form);
    grid->addWidget(remove_, 2, 5);

    // The picker only FILLS the four fields; Apply still states the colour, so one gesture is one command and a
    // picked colour a user abandons never reaches the definition.
    auto* pick = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Pick colour…")), form);
    grid->addWidget(pick, 2, 1, 1, 4);
    root->addWidget(form);

    QObject::connect(list_, &QTreeWidget::currentItemChanged, list_,
                     [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onSelectionChanged(current); });
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(list_, &QTreeWidget::customContextMenuRequested, list_,
                     [this](const QPoint& position) { showContextMenu(position); });
    QObject::connect(add_, &QPushButton::clicked, add_, [this] { addMaterial(); });
    QObject::connect(apply_, &QPushButton::clicked, apply_, [this] { applyColor(); });
    QObject::connect(remove_, &QPushButton::clicked, remove_, [this] { removeSelected(); });
    QObject::connect(pick, &QPushButton::clicked, pick, [this] {
        const QColor current(red_->value(), green_->value(), blue_->value(), alpha_->value());
        const QColor chosen = QColorDialog::getColor(current, impl<QWidget>(),
                                                     productText(vn::appfw::translate(u8"robotstudio", u8"Pick colour…")),
                                                     QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) {
            return;
        }
        red_->setValue(chosen.red());
        green_->setValue(chosen.green());
        blue_->setValue(chosen.blue());
        alpha_->setValue(chosen.alpha());
    });

    rebuild();
}

bool MaterialListPanel::addMaterial()
{
    if (!editable()) {
        return false;
    }
    const QString typed = name_->text().trimmed();
    const bool    added = runEdit(u8"add_material", colorArguments(typed, true));
    if (added) {
        selected_name_ = typed;
        name_->clear();
        selectByName(selected_name_);
        suggestName();
        updateFormState();
    }
    return added;
}

bool MaterialListPanel::applyColor()
{
    if (!editable() || selected_name_.isEmpty() || !selectedIsColor()) {
        return false;
    }
    return runEdit(u8"set_material_color", colorArguments(selected_name_, false));
}

bool MaterialListPanel::removeSelected()
{
    if (!editable() || selected_name_.isEmpty()) {
        return false;
    }
    return runEdit(u8"remove_material",
                   vn::appfw::CommandArguments::fromValues(
                     { { u8"material", vn::appfw::CommandValue(commandText(selected_name_)) } }));
}

void MaterialListPanel::rebuild()
{
    rebuilding_ = true;
    list_->clear();

    const vn::robotics::workcell::Device* device = builderDevice();
    shown_device_                                 = device;
    if (device != nullptr) {
        for (const vn::robotics::workcell::DeviceMaterial& entry : device->materials()) {
            auto* item = new QTreeWidgetItem(list_);
            item->setText(0, productText(entry.name));
            item->setText(1, QString::number(robotstudio::kit::materialUseCount(*device, entry.name)));
            item->setData(0, Qt::UserRole, productText(entry.name));
            if (const std::optional<QColor> shown = entryColor(entry)) {
                item->setIcon(0, swatchIcon(*shown));
                item->setToolTip(0, colorText(*shown));
            }
            else if (entry.material != nullptr) {
                item->setToolTip(0, productText(vn::appfw::translate(u8"robotstudio", u8"Not a colour material")));
            }
        }
    }

    rebuilding_ = false;
    selectByName(selected_name_);
    suggestName();
    updateFormState();
}

void MaterialListPanel::onViewStateChanged()
{
    // The rows follow the SELECTED device, so a selection that names another device rebuilds them. A pose change
    // names the same device and does nothing, and no row of this panel feeds the view, so this rebuild never runs
    // inside this panel's own signal (`C17`).
    if (builderDevice() != shown_device_) {
        rebuild();
    }
}

void MaterialListPanel::onSelectionChanged(QTreeWidgetItem* current)
{
    if (rebuilding_) {
        return;
    }
    selected_name_ = current != nullptr ? current->text(0) : QString();

    if (const vn::robotics::workcell::DeviceMaterial* entry = selectedMaterial(); entry != nullptr) {
        if (const std::optional<QColor> shown = entryColor(*entry)) {
            red_->setValue(shown->red());
            green_->setValue(shown->green());
            blue_->setValue(shown->blue());
            alpha_->setValue(shown->alpha());
        }
    }
    updateFormState();
}

void MaterialListPanel::selectByName(const QString& name)
{
    if (!name.isEmpty()) {
        for (int row = 0; row < list_->topLevelItemCount(); ++row) {
            QTreeWidgetItem* item = list_->topLevelItem(row);
            if (item != nullptr && item->text(0) == name) {
                list_->setCurrentItem(item);
                return;
            }
        }
    }
    if (list_->currentItem() != nullptr) {
        list_->setCurrentItem(nullptr); // the entry is gone (or never was): the draft follows the library
    }
}

void MaterialListPanel::suggestName()
{
    if (!name_->text().isEmpty()) {
        return;
    }
    const vn::robotics::workcell::Device* device = builderDevice();
    int                                   number = device != nullptr ? static_cast<int>(device->materials().size()) + 1 : 1;
    QString                               candidate;
    do {
        candidate = QStringLiteral("material_%1").arg(number++);
    } while (device != nullptr && std::any_of(device->materials().begin(), device->materials().end(),
                                               [&candidate](const auto& entry) { return productText(entry.name) == candidate; }));
    name_->setText(candidate);
}

void MaterialListPanel::updateFormState()
{
    const bool can_edit  = editable();
    const bool has_color = selectedIsColor();
    name_->setEnabled(can_edit);
    for (QSpinBox* box : { red_, green_, blue_, alpha_ }) {
        box->setEnabled(can_edit);
    }
    add_->setEnabled(can_edit);
    apply_->setEnabled(can_edit && has_color);
    remove_->setEnabled(can_edit && !selected_name_.isEmpty());
}

const vn::robotics::workcell::DeviceMaterial* MaterialListPanel::selectedMaterial()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr || selected_name_.isEmpty()) {
        return nullptr;
    }
    for (const vn::robotics::workcell::DeviceMaterial& entry : device->materials()) {
        if (productText(entry.name) == selected_name_) {
            return &entry;
        }
    }
    return nullptr;
}

bool MaterialListPanel::selectedIsColor()
{
    const vn::robotics::workcell::DeviceMaterial* entry = selectedMaterial();
    return entry != nullptr && entryColor(*entry).has_value();
}

vn::appfw::CommandArguments MaterialListPanel::colorArguments(const QString& name, bool adding) const
{
    const std::array<int, 4> channels = colorFields();
    // The name's key differs with the verb: Add creates an entry, Apply recolours the material it names.
    const char8_t* key = adding ? u8"name" : u8"material";
    return vn::appfw::CommandArguments::fromValues(
      { { vn::String(key), vn::appfw::CommandValue(commandText(name)) },
        { u8"red", vn::appfw::CommandValue(channels[0]) },
        { u8"green", vn::appfw::CommandValue(channels[1]) },
        { u8"blue", vn::appfw::CommandValue(channels[2]) },
        { u8"alpha", vn::appfw::CommandValue(channels[3]) } });
}

void MaterialListPanel::showContextMenu(const QPoint& position)
{
    QTreeWidgetItem* item = list_->itemAt(position);
    if (item == nullptr) {
        return;
    }
    list_->setCurrentItem(item);

    QMenu    menu(list_);
    QAction* apply_action  = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Apply colour")));
    QAction* remove_action = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Remove material")));
    apply_action->setEnabled(apply_->isEnabled());
    remove_action->setEnabled(remove_->isEnabled());

    QAction* chosen = menu.exec(list_->viewport()->mapToGlobal(position));
    if (chosen == apply_action) {
        applyColor();
    }
    else if (chosen == remove_action) {
        removeSelected();
    }
}

} // namespace robotstudio

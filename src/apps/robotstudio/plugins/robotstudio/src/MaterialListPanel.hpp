#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

#include <QAction>
#include <QColor>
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

#include "PanelBase.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.materials`: the material library of the device the builder shows, with add / recolour /
 *        remove.
 *
 * @details
 * - ROWS ARE THE DOCUMENT'S LIBRARY (2.10): `builderDevice()` names the device - a device document's own definition, or
 *   the picture's selected device in a scene - and every `Device::materials()` entry is one row, with the count of link
 *   visuals that reference it. The count and the removal rule ask the same kit predicate, so the panel cannot show
 *   "unused" for an entry the kit would refuse (`G1`).
 * - THE PANEL OWNS NO MODEL: Add, Apply colour and Remove dispatch `add_material` / `set_material_color` /
 *   `remove_material` through `PanelBase::runEdit`, exactly like the builder's other forms (`C8`). A device document is
 *   editable; a scene shows the selected device's library read-only, because a scene instance has no definition to
 *   install.
 * - THE FIELDS ARE A DRAFT, NOT STATE: a row selection loads its colour into the four channel fields so Apply can state
 *   a new one; the name field only names a NEW material. The selection is kept BY NAME across a rebuild, so applying a
 *   colour leaves the same row selected.
 * - A row's swatch is the one way to tell colours apart at a glance; a non-colour material shows no swatch and its
 *   Apply is disabled, because one RGBA field cannot state it (`P12`).
 */
class MaterialListPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit MaterialListPanel(QWidget* parent = nullptr)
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
        root->addWidget(form);

        QObject::connect(list_, &QTreeWidget::currentItemChanged, list_,
                         [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onSelectionChanged(current); });
        list_->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(list_, &QTreeWidget::customContextMenuRequested, list_,
                         [this](const QPoint& position) { showContextMenu(position); });
        QObject::connect(add_, &QPushButton::clicked, add_, [this] { addMaterial(); });
        QObject::connect(apply_, &QPushButton::clicked, apply_, [this] { applyColor(); });
        QObject::connect(remove_, &QPushButton::clicked, remove_, [this] { removeSelected(); });

        rebuild();
    }

  public:
    /// Number of rows, in the library's order.
    int rowCount() const
    {
        return list_->topLevelItemCount();
    }

    /// The row's material name.
    QString rowText(int row) const
    {
        const QTreeWidgetItem* item = list_->topLevelItem(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /// The row's usage count (how many link visuals reference the entry).
    QString rowUsage(int row) const
    {
        const QTreeWidgetItem* item = list_->topLevelItem(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /// Whether the row carries a colour swatch.
    bool rowHasSwatch(int row) const
    {
        const QTreeWidgetItem* item = list_->topLevelItem(row);
        return item != nullptr && !item->icon(0).isNull();
    }

    /// Whether the row is the current one.
    bool rowSelected(int row) const
    {
        return list_->currentItem() == list_->topLevelItem(row);
    }

    /// Selects a row the way a click does; its colour loads into the fields.
    void selectRow(int row)
    {
        list_->setCurrentItem(list_->topLevelItem(row));
    }

    /// Sets the name field (the name a new material would take).
    void setNewName(const QString& name)
    {
        name_->setText(name);
    }

    /// The name field's current text.
    QString newName() const
    {
        return name_->text();
    }

    /// Sets the four channel fields (0..255 each).
    void setColorFields(int red, int green, int blue, int alpha)
    {
        red_->setValue(red);
        green_->setValue(green);
        blue_->setValue(blue);
        alpha_->setValue(alpha);
    }

    /// The four channel fields, in R, G, B, A order.
    std::array<int, 4> colorFields() const
    {
        return { red_->value(), green_->value(), blue_->value(), alpha_->value() };
    }

    /// Whether the document behind the panel is a definition the verbs may edit.
    bool editable() const
    {
        return document() != nullptr && document()->definitionDevice() != nullptr;
    }

    /// The Add button's action: `add_material` with the fields' name and colour.
    bool addMaterial()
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

    /// The Apply button's action: `set_material_color` for the selected row and the fields' colour.
    bool applyColor()
    {
        if (!editable() || selected_name_.isEmpty() || !selectedIsColor()) {
            return false;
        }
        return runEdit(u8"set_material_color", colorArguments(selected_name_, false));
    }

    /// The Remove button's action: `remove_material` for the selected row.
    bool removeSelected()
    {
        if (!editable() || selected_name_.isEmpty()) {
            return false;
        }
        return runEdit(u8"remove_material",
                       vn::appfw::CommandArguments::fromValues(
                         { { u8"material", vn::appfw::CommandValue(commandText(selected_name_)) } }));
    }

  protected:
    void rebuild() override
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
                if (const auto* color = dynamic_cast<const vn::models::ColorMaterial*>(entry.material.get()); color != nullptr) {
                    const QColor shown = screenColor(color->color());
                    item->setIcon(0, swatchIcon(shown));
                    item->setToolTip(0, colorText(shown));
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

    void onViewStateChanged() override
    {
        // The rows follow the SELECTED device, so a selection that names another device rebuilds them. A pose change
        // names the same device and does nothing, and no row of this panel feeds the view, so this rebuild never runs
        // inside this panel's own signal (`C17`).
        if (builderDevice() != shown_device_) {
            rebuild();
        }
    }

  private:
    /// Fills the colour fields from the current row and enables what the row allows.
    void onSelectionChanged(QTreeWidgetItem* current)
    {
        if (rebuilding_) {
            return;
        }
        selected_name_ = current != nullptr ? current->text(0) : QString();

        if (const vn::robotics::workcell::DeviceMaterial* entry = selectedMaterial(); entry != nullptr) {
            if (const auto* color = dynamic_cast<const vn::models::ColorMaterial*>(entry->material.get()); color != nullptr) {
                const QColor shown = screenColor(color->color());
                red_->setValue(shown.red());
                green_->setValue(shown.green());
                blue_->setValue(shown.blue());
                alpha_->setValue(shown.alpha());
            }
        }
        updateFormState();
    }

    /// Selects the row naming one material, if the library still has it.
    void selectByName(const QString& name)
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

    /// Puts a unique `material_N` into the empty name field.
    void suggestName()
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

    /// Enables the fields and buttons the current document and row allow.
    void updateFormState()
    {
        const bool can_edit = editable();
        const bool has_color = selectedIsColor();
        name_->setEnabled(can_edit);
        for (QSpinBox* box : { red_, green_, blue_, alpha_ }) {
            box->setEnabled(can_edit);
        }
        add_->setEnabled(can_edit);
        apply_->setEnabled(can_edit && has_color);
        remove_->setEnabled(can_edit && !selected_name_.isEmpty());
    }

    /// The library entry naming one material, or null.
    [[nodiscard]] const vn::robotics::workcell::DeviceMaterial* selectedMaterial()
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

    /// Whether the selected entry states a base colour the four fields can carry.
    [[nodiscard]] bool selectedIsColor()
    {
        const vn::robotics::workcell::DeviceMaterial* entry = selectedMaterial();
        return entry != nullptr && dynamic_cast<const vn::models::ColorMaterial*>(entry->material.get()) != nullptr;
    }

    /**
     * @brief The arguments Add and Apply share: a name (Add only) and the four channel fields.
     *
     * @param name  The material name.
     * @param adding true for Add (the name is the new entry's), false for Apply (the name is the edited entry's).
     * @return The command arguments.
     */
    [[nodiscard]] vn::appfw::CommandArguments colorArguments(const QString& name, bool adding) const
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

    /// The context menu: the same two edits, acting on the row under the cursor.
    void showContextMenu(const QPoint& position)
    {
        QTreeWidgetItem* item = list_->itemAt(position);
        if (item == nullptr) {
            return;
        }
        list_->setCurrentItem(item);

        QMenu menu(list_);
        QAction* apply_action = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Apply colour")));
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

    /// Converts a model colour (linear) to the 8-bit sRGB value a swatch and a field show.
    static QColor screenColor(const vn::Colorf& color)
    {
        const vn::Color encoded = color.toColor();
        return QColor(encoded.r, encoded.g, encoded.b, encoded.a);
    }

    /// A small colour swatch; the outline keeps white visible on a white surface.
    static QIcon swatchIcon(const QColor& color)
    {
        QPixmap pixmap(12, 12);
        pixmap.fill(color);
        QPainter painter(&pixmap);
        painter.setPen(QColor(60, 60, 60));
        painter.drawRect(0, 0, pixmap.width() - 1, pixmap.height() - 1);
        painter.end();
        return QIcon(pixmap);
    }

    /// The swatch's tooltip: the channels in the panel's own 0..255 spelling.
    static QString colorText(const QColor& color)
    {
        return QStringLiteral("R %1, G %2, B %3, A %4").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
    }

  private:
    QTreeWidget* list_{ nullptr };
    QLineEdit*   name_{ nullptr };
    QSpinBox*    red_{ nullptr };
    QSpinBox*    green_{ nullptr };
    QSpinBox*    blue_{ nullptr };
    QSpinBox*    alpha_{ nullptr };
    QPushButton* add_{ nullptr };
    QPushButton* apply_{ nullptr };
    QPushButton* remove_{ nullptr };
    /// The material the user picked, by name: the one panel state a rebuild carries.
    QString selected_name_;
    /// The device the rows were built for; a view-state change naming another one rebuilds the list.
    const vn::robotics::workcell::Device* shown_device_{ nullptr };
    /// Set while the rows are rebuilt: a selection change is the panel's, not the user's.
    bool rebuilding_{ false };
};

} // namespace robotstudio

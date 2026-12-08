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
    explicit MaterialListPanel(QWidget* parent = nullptr);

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
    bool addMaterial();

    /// The Apply button's action: `set_material_color` for the selected row and the fields' colour.
    bool applyColor();

    /// The Remove button's action: `remove_material` for the selected row.
    bool removeSelected();

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// Fills the colour fields from the current row and enables what the row allows.
    void onSelectionChanged(QTreeWidgetItem* current);

    /// Selects the row naming one material, if the library still has it.
    void selectByName(const QString& name);

    /// Puts a unique `material_N` into the empty name field.
    void suggestName();

    /// Enables the fields and buttons the current document and row allow.
    void updateFormState();

    /// The library entry naming one material, or null.
    [[nodiscard]] const vn::robotics::workcell::DeviceMaterial* selectedMaterial();

    /// Whether the selected entry states a base colour the four fields can carry.
    [[nodiscard]] bool selectedIsColor();

    /**
     * @brief The arguments Add and Apply share: a name (Add only) and the four channel fields.
     *
     * @param name  The material name.
     * @param adding true for Add (the name is the new entry's), false for Apply (the name is the edited entry's).
     * @return The command arguments.
     */
    [[nodiscard]] vn::appfw::CommandArguments colorArguments(const QString& name, bool adding) const;

    /// The context menu: the same two edits, acting on the row under the cursor.
    void showContextMenu(const QPoint& position);

    /// Converts a model colour (linear) to the 8-bit sRGB value a swatch and a field show.
    static QColor screenColor(const vn::Colorf& color);

    /// A small colour swatch; the outline keeps white visible on a white surface.
    static QIcon swatchIcon(const QColor& color);

    /// The swatch's tooltip: the channels in the panel's own 0..255 spelling.
    static QString colorText(const QColor& color);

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

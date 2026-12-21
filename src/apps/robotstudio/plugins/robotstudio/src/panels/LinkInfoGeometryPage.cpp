#include "LinkInfoGeometryPage.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGroupBox>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QString>
#include <QStringList>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/RecentDirectories.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/ColorMaterial.hpp>

#include "FieldValue.hpp"
#include "MaterialSwatch.hpp"
#include "PlacementEdit.hpp"
#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/// The dimensions a geometry added through the panel's Add verb starts with, millimetres.
constexpr double kDefaultSizeMm = 100.0;

/**
 * @brief The translated word a kind states.
 *
 * @details
 * - The token is the row's stable identity and is never translated; the surface owns the words a user reads, so this
 *   switch is UI policy and stays beside the page that shows it (`2.23`).
 *
 * @param row The row to name.
 * @return The translated label.
 */
QString sourceText(const robotstudio::kit::GeometryTypeInfo& row)
{
    if (row.token == u8"box") {
        return productText(vn::appfw::translate(u8"robotstudio", u8"Box"));
    }
    if (row.token == u8"cylinder") {
        return productText(vn::appfw::translate(u8"robotstudio", u8"Cylinder"));
    }
    if (row.token == u8"sphere") {
        return productText(vn::appfw::translate(u8"robotstudio", u8"Sphere"));
    }
    if (row.token == u8"mesh") {
        return productText(vn::appfw::translate(u8"robotstudio", u8"Mesh"));
    }
    return productText(row.token);
}

/**
 * @brief One stored shape's kind, as a table cell and the kind combo state it.
 *
 * @details
 * - A CREATABLE KIND IS NAMED BY ITS OWN WORD (`Box`); a kind this build cannot create is named by its family (`BREP`,
 *   `Point cloud`), because a cell or a combo that said "Box" for a BREP would misreport the geometry (`G4`).
 *
 * @param shape The stored shape.
 * @return The translated word; a dash for a shape no table row and no family names.
 */
QString shapeKindText(const vn::models::Shape& shape)
{
    if (const robotstudio::kit::GeometryTypeInfo* const row = robotstudio::kit::geometryTypeOfShape(shape);
        row != nullptr) {
        return sourceText(*row);
    }

    switch (shape.shapeType()) {
        case vn::models::ShapeType::TriangleMesh:
        case vn::models::ShapeType::QuadMesh:
        case vn::models::ShapeType::MixedMesh:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Mesh"));
        case vn::models::ShapeType::BrepShape:
            return productText(vn::appfw::translate(u8"robotstudio", u8"BREP"));
        case vn::models::ShapeType::PointCloud:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Point cloud"));
        case vn::models::ShapeType::Cone:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Cone"));
        case vn::models::ShapeType::Ellipsoid:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Ellipsoid"));
        default:
            return QStringLiteral("—");
    }
}

/**
 * @brief One body's dimensions in the primitive's own reading.
 *
 * @param shape The stored shape.
 * @return `width × height × depth`, `r, h` or `r`; a dash for a shape no spec states.
 */
QString sizeText(const vn::models::Shape& shape)
{
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(shape);
    if (!size.has_value()) {
        return QStringLiteral("—");
    }

    const robotstudio::kit::GeometryTypeInfo* const row = robotstudio::kit::geometryTypeOfShape(shape);
    if (row != nullptr && row->token == u8"box") {
        return QStringLiteral("%1 × %2 × %3").arg(briefNumber(size->x), briefNumber(size->y), briefNumber(size->z));
    }
    if (row != nullptr && row->token == u8"cylinder") {
        return QStringLiteral("r %1, h %2").arg(briefNumber(size->x), briefNumber(size->y));
    }
    return QStringLiteral("r %1").arg(briefNumber(size->x));
}

/**
 * @brief A placement's two triples, stated as one comma-separated line.
 *
 * @param placement The placement to state.
 * @param rotation  true for the extrinsic-XYZ rotation in degrees, false for the offset in millimetres.
 * @return `x, y, z`.
 */
QString poseText(const robotstudio::kit::GeometryPlacement& placement, bool rotation)
{
    const vn::math::Vec3d& value = rotation ? placement.rotation_deg : placement.offset_mm;
    return QStringLiteral("%1, %2, %3").arg(briefNumber(value.x), briefNumber(value.y), briefNumber(value.z));
}

} // namespace

LinkInfoGeometryPage::LinkInfoGeometryPage(Slot slot, const Widgets& widgets)
  : slot_(slot)
  , widgets_(widgets)
{
    QWidget* const group = widgets_.placement_group;
    placement_           = new PlacementEdit(group);
    static_cast<QVBoxLayout*>(group->layout())->addWidget(placement_);
    placement_->on_edited = [this]() {
        if (on_edited) {
            on_edited();
        }
    };

    for (QDoubleSpinBox* const box : { widgets_.size_x, widgets_.size_y, widgets_.size_z }) {
        box->setRange(0.001, 1.0e6);
        box->setDecimals(3);
        box->setSuffix(QStringLiteral(" mm"));
        box->setMinimumWidth(90);
        guard_.install(box);
    }

    // A FIELD COMMITS WHEN IT IS FINISHED, never on a keystroke: a kind is picked, a size or a path is finished, and the
    // six placement numbers commit through their widget's one callback (`2.30`, `C9`). A pick is the edit only when it
    // names a creatable kind, so the stored kind's own entry commits nothing (`2.36`).
    QObject::connect(widgets_.kind, &QComboBox::activated, widgets_.kind, [this](int index) {
        if (index < 0 || static_cast<std::size_t>(index) >= menu_.size() || menu_[static_cast<std::size_t>(index)] == nullptr) {
            return;
        }
        selectKind(menu_[static_cast<std::size_t>(index)]);
        if (on_edited) {
            on_edited();
        }
    });
    for (QDoubleSpinBox* const box : { widgets_.size_x, widgets_.size_y, widgets_.size_z }) {
        QObject::connect(box, &QDoubleSpinBox::editingFinished, box, [this]() {
            if (on_edited) {
                on_edited();
            }
        });
    }
    QObject::connect(widgets_.file_edit, &QLineEdit::editingFinished, widgets_.file_edit, [this]() {
        if (on_edited) {
            on_edited();
        }
    });
    QObject::connect(widgets_.browse, &QPushButton::clicked, widgets_.browse, [this]() { pickFile(); });
    QObject::connect(widgets_.add, &QPushButton::clicked, widgets_.add, [this]() {
        if (on_added) {
            on_added();
        }
    });
    QObject::connect(widgets_.remove, &QPushButton::clicked, widgets_.remove, [this]() {
        if (on_removed) {
            on_removed();
        }
    });
    QObject::connect(widgets_.table, &QTreeWidget::currentItemChanged, widgets_.table,
                     [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onPicked(current); });

    // The combo lists the kinds creation makes, and the page states the first one until a link names a row.
    if (!robotstudio::kit::geometryTypes().empty()) {
        selectKind(&robotstudio::kit::geometryTypes().front());
    }
}

int LinkInfoGeometryPage::rowCount() const
{
    return widgets_.table->topLevelItemCount();
}

int LinkInfoGeometryPage::selectedRow() const
{
    return widgets_.table->indexOfTopLevelItem(widgets_.table->currentItem());
}

void LinkInfoGeometryPage::select(int row)
{
    widgets_.table->setCurrentItem(widgets_.table->topLevelItem(row));
}

void LinkInfoGeometryPage::state(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link,
                         bool editable)
{
    swatches_ = fillMaterialCombo(device);

    const std::size_t rows = slot_ == Slot::Visual ? link.visuals().size() : link.collisions().size();
    const QString     name = productText(link.name());
    const bool        same_rows =
      shown_device_ == &device && shown_link_name_ == name && shown_count_ == rows;

    // THE PAGE ADOPTS THE LINK BEFORE IT STATES A ROW: stating a row reads it back through this identity (`2.31`).
    shown_device_    = &device;
    shown_link_      = &link;
    shown_link_name_ = name;
    shown_count_     = rows;
    editable_        = editable;

    if (!same_rows) {
        // A different link (or a different count) rebuilds the rows; the row the page was on is kept, clamped.
        const QSignalBlocker blocker(widgets_.table);
        widgets_.table->clear();
        for (std::size_t index = 0; index < rows; ++index) {
            auto* item = new QTreeWidgetItem(widgets_.table);
            item->setText(0, QString::number(static_cast<qulonglong>(index)));
        }
        if (rows > 0) {
            kept_row_ = std::clamp(kept_row_, 0, static_cast<int>(rows) - 1);
            widgets_.table->setCurrentItem(widgets_.table->topLevelItem(kept_row_));
        }
        // No row is a state too: the fields stop stating the row that is gone (`2.37`).
        stateFields();
    }
    else if (fieldsAreStale()) {
        // The row is the same and the model moved under the fields, so the definition is the truth (`2.31`).
        stateFields();
    }

    // The cells are rewritten on every refresh: a row keeps its item, and only its text follows the definition.
    if (slot_ == Slot::Visual) {
        const std::vector<vn::robotics::workcell::Visual>& visuals = link.visuals();
        for (std::size_t index = 0; index < visuals.size(); ++index) {
            if (QTreeWidgetItem* item = widgets_.table->topLevelItem(static_cast<int>(index)); item != nullptr) {
                stateVisualCells(*item, visuals[index]);
            }
        }
    }
    else {
        const std::vector<vn::robotics::workcell::Collision>& bodies = link.collisions();
        for (std::size_t index = 0; index < bodies.size(); ++index) {
            if (QTreeWidgetItem* item = widgets_.table->topLevelItem(static_cast<int>(index)); item != nullptr) {
                stateCollisionCells(*item, bodies[index]);
            }
        }
    }

    if (slot_ == Slot::Visual) {
        widgets_.empty_label->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No visuals on this link.")));
    }
    else {
        widgets_.empty_label->setText(
          editable ? productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies yet."))
                   : productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies on this link.")));
    }
    widgets_.empty_label->setVisible(rows == 0);

    // A different link's rows were built, so the combo states the material the selected row now draws with; the same
    // link keeps the user's pending choice.
    if (!same_rows) {
        syncMaterialChoice();
    }
    stateActions();
}

void LinkInfoGeometryPage::clear()
{
    if (widgets_.material != nullptr) {
        const QSignalBlocker blocker(widgets_.material);
        widgets_.material->clear();
    }
    {
        const QSignalBlocker blocker(widgets_.table);
        widgets_.table->clear();
    }
    shown_device_ = nullptr;
    shown_link_   = nullptr;
    shown_link_name_.clear();
    shown_count_ = 0;
    kept_row_    = 0;
    editable_    = false;
    swatches_.clear();
    stateFields();
    widgets_.empty_label->hide();
    stateActions();
}

void LinkInfoGeometryPage::stateFields()
{
    row_              = -1;
    current_          = nullptr;
    stated_shape_     = nullptr;
    stated_size_      = std::nullopt;
    stated_placement_ = {};

    const int                         selected = selectedRow();
    const std::optional<SlotGeometry> slot     = slotAt(selected);
    if (!slot) {
        updateFields();
        return;
    }

    row_              = selected;
    stated_shape_     = slot->shape.get();
    stated_size_      = slot->shape != nullptr ? robotstudio::kit::geometrySize(*slot->shape) : std::nullopt;
    stated_placement_ = slot->placement;

    // The combo lists the kinds creation makes; a stored kind outside that table is stated as its own entry, once, so
    // the field says what the row IS and picking a creatable kind is the conversion (`2.36`, `RS19`).
    {
        const QSignalBlocker blocker(widgets_.kind);
        widgets_.kind->clear();
        menu_.clear();
        const robotstudio::kit::GeometryTypeInfo* const type =
          slot->shape != nullptr ? robotstudio::kit::geometryTypeOfShape(*slot->shape) : nullptr;
        if (type == nullptr) {
            widgets_.kind->addItem(slot->shape != nullptr ? shapeKindText(*slot->shape) : QStringLiteral("—"));
            menu_.push_back(nullptr);
        }
        for (const robotstudio::kit::GeometryTypeInfo& entry : robotstudio::kit::geometryTypes()) {
            widgets_.kind->addItem(sourceText(entry));
            menu_.push_back(&entry);
        }
        current_ = type;
        const int index = menuIndex(type);
        widgets_.kind->setCurrentIndex(index >= 0 ? index : 0);
    }

    if (stated_size_.has_value()) {
        widgets_.size_x->setValue(stated_size_->x);
        widgets_.size_y->setValue(stated_size_->y);
        widgets_.size_z->setValue(stated_size_->z);
    }
    // The model keeps no path for a mesh, so the field starts empty and a file is stated only to replace the geometry.
    widgets_.file_edit->clear();
    placement_->setOffset(slot->placement.offset_mm.x, slot->placement.offset_mm.y, slot->placement.offset_mm.z);
    placement_->setRotation(slot->placement.rotation_deg.x, slot->placement.rotation_deg.y,
                            slot->placement.rotation_deg.z);
    updateFields();
}

std::optional<LinkInfoGeometryPage::SlotGeometry> LinkInfoGeometryPage::geometry() const
{
    return slotAt(selectedRow());
}

LinkInfoGeometryPage::Delta LinkInfoGeometryPage::delta(const SlotGeometry& slot) const
{
    // THE KIND IS THE ROW'S TABLE ENTRY: a kind this build cannot create has none, so picking a creatable one is a
    // difference even where the two words would read alike (`2.36`, `RS19`).
    const robotstudio::kit::GeometryTypeInfo* const row =
      slot.shape != nullptr ? robotstudio::kit::geometryTypeOfShape(*slot.shape) : nullptr;

    Delta out;
    out.kind = current_ != row;
    const std::optional<vn::math::Vec3d> size =
      slot.shape != nullptr ? robotstudio::kit::geometrySize(*slot.shape) : std::nullopt;
    // A dimension is compared only while the kind stands still: a new kind is built from the fields anyway.
    const vn::math::Vec3d typed{ widgets_.size_x->value(), widgets_.size_y->value(), widgets_.size_z->value() };
    out.size = !out.kind && size.has_value() && tripleDiffers(typed, *size, kFieldTolerance);
    // The model keeps no path, so a file row that states one is always an edit (`2.36`).
    out.file = statesFile() && !widgets_.file_edit->text().trimmed().isEmpty();

    const robotstudio::kit::GeometryPlacement place = placement();
    out.placement = tripleDiffers(place.offset_mm, slot.placement.offset_mm, kFieldTolerance) ||
                    tripleDiffers(place.rotation_deg, slot.placement.rotation_deg, kFieldTolerance);
    return out;
}

robotstudio::kit::GeometrySource LinkInfoGeometryPage::source() const
{
    robotstudio::kit::GeometrySource values;
    if (current_ != nullptr) {
        values.type = current_->type;
    }
    values.size_mm = { widgets_.size_x->value(), widgets_.size_y->value(), widgets_.size_z->value() };
    if (statesFile()) {
        values.file = commandText(widgets_.file_edit->text().trimmed());
    }
    return values;
}

robotstudio::kit::GeometryPlacement LinkInfoGeometryPage::placement() const
{
    robotstudio::kit::GeometryPlacement value;
    value.offset_mm    = placement_->offset();
    value.rotation_deg = placement_->rotation();
    return value;
}

bool LinkInfoGeometryPage::statesFile() const noexcept
{
    return current_ != nullptr && !current_->file_extensions.empty();
}

robotstudio::kit::GeometrySource LinkInfoGeometryPage::defaultSource()
{
    robotstudio::kit::GeometrySource source;
    if (!robotstudio::kit::geometryTypes().empty()) {
        source.type = robotstudio::kit::geometryTypes().front().type;
    }
    source.size_mm = { kDefaultSizeMm, kDefaultSizeMm, kDefaultSizeMm };
    return source;
}

void LinkInfoGeometryPage::putKind(const vn::String& token)
{
    selectKind(robotstudio::kit::geometryTypeFromToken(token));
}

void LinkInfoGeometryPage::putFile(const vn::String& file)
{
    widgets_.file_edit->setText(productText(file));
}

void LinkInfoGeometryPage::putSize(double x, double y, double z)
{
    widgets_.size_x->setValue(x);
    widgets_.size_y->setValue(y);
    widgets_.size_z->setValue(z);
}

void LinkInfoGeometryPage::putPlacement(const vn::math::Vec3d& offset, const vn::math::Vec3d& degrees)
{
    placement_->setOffset(offset.x, offset.y, offset.z);
    placement_->setRotation(degrees.x, degrees.y, degrees.z);
}

QString LinkInfoGeometryPage::materialChoice() const
{
    return widgets_.material != nullptr ? widgets_.material->currentText() : QString();
}

void LinkInfoGeometryPage::setMaterialChoice(const QString& name)
{
    if (widgets_.material == nullptr) {
        return;
    }
    widgets_.material->setCurrentIndex(widgets_.material->findText(name));
    stateActions();
}

std::optional<LinkInfoGeometryPage::SlotGeometry> LinkInfoGeometryPage::slotAt(int row) const
{
    if (shown_link_ == nullptr || row < 0) {
        return std::nullopt;
    }
    const std::size_t index = static_cast<std::size_t>(row);
    if (slot_ == Slot::Visual) {
        if (index >= shown_link_->visuals().size()) {
            return std::nullopt;
        }
        const vn::robotics::workcell::Visual& body = shown_link_->visuals()[index];
        return SlotGeometry{ body.shape(), robotstudio::kit::geometryPlacement(body.tf()) };
    }
    if (index >= shown_link_->collisions().size()) {
        return std::nullopt;
    }
    const vn::robotics::workcell::Collision& body = shown_link_->collisions()[index];
    return SlotGeometry{ body.shape(), robotstudio::kit::geometryPlacement(body.tf()) };
}

void LinkInfoGeometryPage::onPicked(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        kept_row_ = widgets_.table->indexOfTopLevelItem(current);
    }
    stateFields();
    syncMaterialChoice();
    stateActions();
}

void LinkInfoGeometryPage::selectKind(const robotstudio::kit::GeometryTypeInfo* row)
{
    if (row == nullptr || row == current_) {
        return;
    }

    // The sizes and the path live only in this page's draft, so the kind being left keeps what the user typed.
    if (current_ != nullptr) {
        memory_[current_] = Draft{ { widgets_.size_x->value(), widgets_.size_y->value(), widgets_.size_z->value() },
                                   widgets_.file_edit->text() };
    }
    current_ = row;

    if (const auto remembered = memory_.find(row); remembered != memory_.end()) {
        widgets_.size_x->setValue(remembered->second.size_mm.x);
        widgets_.size_y->setValue(remembered->second.size_mm.y);
        widgets_.size_z->setValue(remembered->second.size_mm.z);
        widgets_.file_edit->setText(remembered->second.file);
    }
    else {
        widgets_.size_x->setValue(kDefaultSizeMm);
        widgets_.size_y->setValue(kDefaultSizeMm);
        widgets_.size_z->setValue(kDefaultSizeMm);
        widgets_.file_edit->clear();
    }

    const int index = menuIndex(row);
    if (index >= 0 && widgets_.kind->currentIndex() != index) {
        const QSignalBlocker blocker(widgets_.kind);
        widgets_.kind->setCurrentIndex(index);
    }
    updateFields();
}

int LinkInfoGeometryPage::menuIndex(const robotstudio::kit::GeometryTypeInfo* row) const
{
    for (std::size_t index = 0; index < menu_.size(); ++index) {
        if (menu_[index] == row) {
            return static_cast<int>(index);
        }
    }
    return row == nullptr && !menu_.empty() && menu_.front() == nullptr ? 0 : -1;
}

void LinkInfoGeometryPage::updateFields()
{
    const bool         file_row   = statesFile();
    const bool         box        = current_ != nullptr && current_->token == u8"box";
    const bool         cylinder   = current_ != nullptr && current_->token == u8"cylinder";
    const std::uint8_t dimensions = current_ != nullptr ? current_->dimensions : 0;

    widgets_.size_x->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionX) != 0);
    widgets_.size_y->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionY) != 0);
    widgets_.size_z->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionZ) != 0);

    // The path row is one row: its caption belongs to the field, so it hides with it.
    widgets_.file_row->setVisible(file_row);
    widgets_.file_label->setVisible(file_row);
    widgets_.file_edit->setEnabled(editable_);
    widgets_.browse->setEnabled(editable_);
    widgets_.kind->setEnabled(editable_);
    placement_->setEditable(editable_);
    widgets_.add->setEnabled(editable_);

    // One literal per branch, not a conditional inside translate(): the catalogue is extracted from what the call
    // states, and a conditional would leave two of these names untranslatable.
    widgets_.size_x->setToolTip(productText(box ? vn::appfw::translate(u8"robotstudio", u8"Width (mm)")
                                                : vn::appfw::translate(u8"robotstudio", u8"Radius (mm)")));
    widgets_.size_y->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Height (mm)")));
    widgets_.size_z->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Depth (mm)")));

    vn::String hint;
    if (file_row) {
        hint = vn::appfw::translate(u8"robotstudio", u8"Mesh: read from the file");
    }
    else if (box) {
        hint = vn::appfw::translate(u8"robotstudio", u8"Box: width \u00d7 height \u00d7 depth");
    }
    else if (cylinder) {
        hint = vn::appfw::translate(u8"robotstudio", u8"Cylinder: radius and height");
    }
    else {
        hint = vn::appfw::translate(u8"robotstudio", u8"Sphere: one radius");
    }
    widgets_.hint->setText(productText(hint));
}

bool LinkInfoGeometryPage::fieldsAreStale() const
{
    if (row_ < 0 || row_ != selectedRow()) {
        return true;
    }
    const std::optional<SlotGeometry> slot = slotAt(row_);
    if (!slot) {
        return true;
    }
    if (slot->shape.get() != stated_shape_) {
        return true;
    }
    if (slot->shape == nullptr) {
        return false;
    }
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*slot->shape);
    if (size.has_value() != stated_size_.has_value()) {
        return true;
    }
    if (size.has_value() && tripleDiffers(*size, *stated_size_, kStateTolerance)) {
        return true;
    }
    // The MODEL moved, not the fields: the comparison is the kit's own precision, because nothing was rounded here.
    return tripleDiffers(slot->placement.offset_mm, stated_placement_.offset_mm, kStateTolerance) ||
           tripleDiffers(slot->placement.rotation_deg, stated_placement_.rotation_deg, kStateTolerance);
}

std::map<QString, QColor> LinkInfoGeometryPage::fillMaterialCombo(const vn::robotics::workcell::Device& device)
{
    std::map<QString, QColor> colours;
    if (widgets_.material == nullptr) {
        return colours;
    }

    // The combo offers the library on every refresh with each entry's swatch, while keeping the user's choice: a
    // definition install replaces the library entries, and a choice that survived it is still the same name.
    const QString        chosen = widgets_.material->currentText();
    const QSignalBlocker blocker(widgets_.material);
    widgets_.material->clear();
    for (const vn::robotics::workcell::DeviceMaterial& entry : device.materials()) {
        const QString name = productText(entry.name);
        widgets_.material->addItem(name);
        const auto* colour = dynamic_cast<const vn::models::ColorMaterial*>(entry.material.get());
        if (colour == nullptr) {
            continue;
        }
        const int    item  = widgets_.material->count() - 1;
        const QColor shown = screenColor(colour->color());
        widgets_.material->setItemIcon(item, swatchIcon(shown));
        widgets_.material->setItemData(item, colorText(shown), Qt::ToolTipRole);
        colours.emplace(name, shown);
    }
    const int index = widgets_.material->findText(chosen);
    widgets_.material->setCurrentIndex(index >= 0 ? index : (widgets_.material->count() > 0 ? 0 : -1));
    return colours;
}

void LinkInfoGeometryPage::syncMaterialChoice()
{
    if (widgets_.material == nullptr) {
        return;
    }
    QString material;
    if (shown_link_ != nullptr && row_ >= 0 &&
        static_cast<std::size_t>(row_) < shown_link_->visuals().size()) {
        material = productText(shown_link_->visuals()[static_cast<std::size_t>(row_)].materialName());
    }
    // An empty name (the row draws with an inline material) is not in the library, so findText answers -1 and the combo
    // shows no entry; the user still picks one to bind it.
    const QSignalBlocker blocker(widgets_.material);
    widgets_.material->setCurrentIndex(widgets_.material->findText(material));
}

void LinkInfoGeometryPage::stateActions()
{
    // The combo stays usable whenever the library has entries, even for a row that draws with no library material (its
    // current index is then -1): the user can still choose one, and the pick is the edit (`2.30`, `C9`).
    if (widgets_.material != nullptr) {
        widgets_.material->setEnabled(editable_ && widgets_.material->count() > 0);
    }
    widgets_.remove->setEnabled(editable_ && widgets_.table->currentItem() != nullptr);
}

void LinkInfoGeometryPage::stateVisualCells(QTreeWidgetItem& item, const vn::robotics::workcell::Visual& visual) const
{
    // The Shape column names the KIND, the word the Collision page states beside it: a shape's own name is a library
    // detail a mesh read from a file often lacks, and a blank cell would hide what the row is (`G4`, `G6`).
    const vn::sptr<vn::models::Shape>& shape = visual.shape();
    item.setText(1, shape != nullptr ? shapeKindText(*shape) : QStringLiteral("—"));
    item.setToolTip(1, item.text(1));

    // The Material column reads the surface at a glance: the entry's own swatch and channels when it is a colour,
    // otherwise the bare name (`G11`).
    const QString material = productText(visual.materialName());
    item.setText(2, material);
    if (const auto found = swatches_.find(material); found != swatches_.end()) {
        item.setIcon(2, swatchIcon(found->second));
        item.setToolTip(2, colorText(found->second));
    }
    else {
        item.setIcon(2, QIcon());
        item.setToolTip(2, material);
    }
}

void LinkInfoGeometryPage::stateCollisionCells(QTreeWidgetItem& item, const vn::robotics::workcell::Collision& body) const
{
    const vn::sptr<vn::models::Shape>& shape = body.shape();
    item.setText(1, shape != nullptr ? shapeKindText(*shape) : QStringLiteral("—"));
    item.setText(2, shape != nullptr ? sizeText(*shape) : QStringLiteral("—"));
    item.setText(3, poseText(robotstudio::kit::geometryPlacement(body.tf()), false));
    item.setText(4, poseText(robotstudio::kit::geometryPlacement(body.tf()), true));
    for (int column = 1; column < 5; ++column) {
        item.setToolTip(column, item.text(column)); // a stretched column elides a long triple
    }
}

void LinkInfoGeometryPage::pickFile()
{
    if (!statesFile()) {
        return;
    }

    QStringList patterns;
    for (const vn::String& extension : current_->file_extensions) {
        patterns << QStringLiteral("*.") + productText(extension);
    }
    QStringList filters;
    filters << productText(vn::appfw::translate(u8"robotstudio", u8"Geometry files")) + QStringLiteral(" (") +
                 patterns.join(QStringLiteral(" ")) + QStringLiteral(")");

    // The picker starts at the field's path when it names one, else where the product's dialogs last were: the same
    // rule the framework's own pickers follow (RecentDirectories::startPath()), asked of the same service.
    vn::appfw::Application* const app        = vn::appfw::Application::current();
    const std::filesystem::path   typed_path(commandText(widgets_.file_edit->text()).as_std_u8str());
    std::filesystem::path         start_path = typed_path;
    if (auto* recents = app != nullptr ? app->recentDirectories() : nullptr; recents != nullptr) {
        start_path = recents->startPath(typed_path);
    }

    const QString chosen = QFileDialog::getOpenFileName(
      widgets_.file_edit, productText(vn::appfw::translate(u8"robotstudio", u8"Select a geometry file")),
      productText(vn::String(start_path.u8string())), filters.join(QStringLiteral(";;")));
    if (chosen.isEmpty()) {
        return;
    }
    if (auto* recents = app != nullptr ? app->recentDirectories() : nullptr; recents != nullptr) {
        recents->remember(std::filesystem::path(commandText(chosen).as_std_u8str()));
    }
    widgets_.file_edit->setText(chosen);
    if (on_edited) {
        on_edited();
    }
}

} // namespace robotstudio

#include "GeometryEditForm.hpp"

#include <algorithm>
#include <functional>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The translated word a row's picker shows.
 *
 * @details
 * - The token is the row's stable identity and is never translated; the surface owns the words a user reads, so this
 *   switch is UI policy and stays in the form (`2.23`).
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
 * @brief The combo index one row occupies, or -1.
 *
 * @param row The row to find.
 * @return The index in `geometryTypes()`, or -1.
 */
int rowIndex(const robotstudio::kit::GeometryTypeInfo* row)
{
    const std::span<const robotstudio::kit::GeometryTypeInfo> rows = robotstudio::kit::geometryTypes();
    for (std::size_t index = 0; index < rows.size(); ++index) {
        if (&rows[index] == row) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

} // namespace

GeometryEditForm::GeometryEditForm(QWidget* parent)
  : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(8, 4, 8, 4);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(1, 1);

    int      row    = 0;
    source_         = new QComboBox(this);
    for (const robotstudio::kit::GeometryTypeInfo& entry : robotstudio::kit::geometryTypes()) {
        source_->addItem(sourceText(entry));
    }
    auto* source_row = new QHBoxLayout();
    source_row->addWidget(source_, 1);
    addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Kind"), source_row);

    file_   = new QLineEdit(this);
    browse_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Browse\u2026")), this);
    auto* file_row = new QHBoxLayout();
    file_row->addWidget(file_, 1);
    file_row->addWidget(browse_);
    addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"File"), file_row);

    auto* size_row = new QHBoxLayout();
    for (int index = 0; index < 3; ++index) {
        size_[index] = new QDoubleSpinBox(this);
        size_[index]->setRange(0.001, 1.0e6);
        size_[index]->setDecimals(3);
        size_[index]->setSuffix(QStringLiteral(" mm"));
        size_[index]->setMinimumWidth(90);
        guard_.install(size_[index]);
        size_row->addWidget(size_[index]);
    }
    addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Size"), size_row);

    // The sentence that names what the numbers mean; a second row of captions would repeat this one.
    hint_ = new QLabel(this);
    hint_->setWordWrap(true);
    hint_->setEnabled(false); // muted: a hint, not a control
    grid->addWidget(hint_, row, 1);
    ++row;

    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Offset"), offset_, QStringLiteral(" mm"));
    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Rotation"), rotation_, QStringLiteral(" °"));

    add_          = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Add geometry")), this);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(add_);
    grid->addLayout(buttons, row, 0, 1, 2);
    grid->setRowStretch(++row, 1);

    QObject::connect(source_, &QComboBox::currentIndexChanged, this, [this](int index) {
        const std::span<const robotstudio::kit::GeometryTypeInfo> rows = robotstudio::kit::geometryTypes();
        if (index >= 0 && static_cast<std::size_t>(index) < rows.size()) {
            selectRow(&rows[static_cast<std::size_t>(index)]);
        }
    });
    QObject::connect(browse_, &QPushButton::clicked, this, [this]() { pickFile(); });
    QObject::connect(add_, &QPushButton::clicked, this, [this]() { add(); });

    if (!robotstudio::kit::geometryTypes().empty()) {
        selectRow(&robotstudio::kit::geometryTypes().front());
    }
    setEditable(false);
}

void GeometryEditForm::setEditable(bool editable)
{
    editable_ = editable;
    source_->setEnabled(editable);
    file_->setEnabled(editable);
    browse_->setEnabled(editable);
    for (QDoubleSpinBox* box : size_) {
        box->setEnabled(false); // updateSourceFields() decides which of them the row reads
    }
    for (QDoubleSpinBox* box : offset_) {
        box->setEnabled(editable);
    }
    for (QDoubleSpinBox* box : rotation_) {
        box->setEnabled(editable);
    }
    add_->setEnabled(editable);
    updateSourceFields();
    setEnabled(editable);
}

robotstudio::kit::GeometrySource GeometryEditForm::source() const
{
    robotstudio::kit::GeometrySource values;
    if (current_ != nullptr) {
        values.type = current_->type;
    }
    values.size_mm = { size_[0]->value(), size_[1]->value(), size_[2]->value() };
    if (current_ != nullptr && !current_->file_extensions.empty()) {
        values.file = commandText(file_->text().trimmed());
    }
    return values;
}

robotstudio::kit::GeometryPlacement GeometryEditForm::placement() const
{
    robotstudio::kit::GeometryPlacement placement;
    placement.offset_mm   = { offset_[0]->value(), offset_[1]->value(), offset_[2]->value() };
    placement.rotation_deg = { rotation_[0]->value(), rotation_[1]->value(), rotation_[2]->value() };
    return placement;
}

robotstudio::kit::GeometrySpec GeometryEditForm::spec() const
{
    robotstudio::kit::GeometrySpec spec;
    spec.source    = source();
    spec.placement = placement();
    return spec;
}

void GeometryEditForm::setSource(const vn::String& token)
{
    selectRow(robotstudio::kit::geometryTypeFromToken(token));
}

void GeometryEditForm::setSize(double x, double y, double z)
{
    size_[0]->setValue(x);
    size_[1]->setValue(y);
    size_[2]->setValue(z);
}

void GeometryEditForm::setFile(const vn::String& file)
{
    file_->setText(productText(file));
}

void GeometryEditForm::setOffset(double x, double y, double z)
{
    offset_[0]->setValue(x);
    offset_[1]->setValue(y);
    offset_[2]->setValue(z);
}

void GeometryEditForm::setRotation(double x, double y, double z)
{
    rotation_[0]->setValue(x);
    rotation_[1]->setValue(y);
    rotation_[2]->setValue(z);
}

void GeometryEditForm::setAddText(const vn::String& text)
{
    add_->setText(productText(text));
}

bool GeometryEditForm::add()
{
    if (!editable_ || !on_add) {
        return false;
    }
    on_add();
    return true;
}

void GeometryEditForm::selectRow(const robotstudio::kit::GeometryTypeInfo* row)
{
    if (row == nullptr || row == current_) {
        return;
    }

    // The sizes and the path live only in this draft, so the row being left keeps what the user typed.
    if (current_ != nullptr) {
        memory_[current_] = typedValues();
    }
    current_ = row;

    const auto remembered = memory_.find(row);
    if (remembered != memory_.end()) {
        setSize(remembered->second.size_mm.x, remembered->second.size_mm.y, remembered->second.size_mm.z);
        setFile(remembered->second.file);
    }
    else {
        setSize(100.0, 100.0, 100.0);
        setFile(vn::String{});
    }

    const int index = rowIndex(row);
    if (index >= 0 && source_->currentIndex() != index) {
        const QSignalBlocker blocker(source_);
        source_->setCurrentIndex(index);
    }
    updateSourceFields();
}

void GeometryEditForm::updateSourceFields()
{
    const bool file_row = current_ != nullptr && !current_->file_extensions.empty();
    const bool box      = current_ != nullptr && current_->token == u8"box";
    const bool cylinder = current_ != nullptr && current_->token == u8"cylinder";

    const std::uint8_t dimensions = current_ != nullptr ? current_->dimensions : 0;
    size_[0]->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionX) != 0);
    size_[1]->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionY) != 0);
    size_[2]->setEnabled(editable_ && (dimensions & robotstudio::kit::kDimensionZ) != 0);

    file_->setVisible(file_row);
    browse_->setVisible(file_row);

    // One literal per branch, not a conditional inside translate(): the catalogue is extracted from what the call
    // states, and a conditional would leave two of these names untranslatable.
    size_[0]->setToolTip(productText(box ? vn::appfw::translate(u8"robotstudio", u8"Width (mm)")
                                           : vn::appfw::translate(u8"robotstudio", u8"Radius (mm)")));
    size_[1]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Height (mm)")));
    size_[2]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Depth (mm)")));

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
    hint_->setText(productText(hint));

    add_->setEnabled(editable_);
}

robotstudio::kit::GeometrySource GeometryEditForm::typedValues() const
{
    robotstudio::kit::GeometrySource values;
    if (current_ != nullptr) {
        values.type = current_->type;
    }
    values.size_mm = { size_[0]->value(), size_[1]->value(), size_[2]->value() };
    values.file    = commandText(file_->text().trimmed());
    return values;
}

void GeometryEditForm::pickFile()
{
    if (!editable_ || current_ == nullptr || current_->file_extensions.empty()) {
        return;
    }

    QStringList patterns;
    for (const vn::String& extension : current_->file_extensions) {
        patterns << QStringLiteral("*.") + productText(extension);
    }
    QStringList filters;
    filters << productText(vn::appfw::translate(u8"robotstudio", u8"Geometry files")) + QStringLiteral(" (") +
                 patterns.join(QStringLiteral(" ")) + QStringLiteral(")");

    const QString chosen = QFileDialog::getOpenFileName(
      this, productText(vn::appfw::translate(u8"robotstudio", u8"Select a geometry file")), file_->text(),
      filters.join(QStringLiteral(";;")));
    if (!chosen.isEmpty()) {
        file_->setText(chosen);
    }
}

void GeometryEditForm::addRow(QGridLayout& grid, int& row, const vn::String& caption, QLayout* fields)
{
    grid.addWidget(new QLabel(productText(caption), grid.parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
    grid.addLayout(fields, row, 1);
    ++row;
}

void GeometryEditForm::addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
                                 const QString& suffix)
{
    auto* fields = new QHBoxLayout();
    for (int index = 0; index < 3; ++index) {
        boxes[index] = new QDoubleSpinBox(grid.parentWidget());
        boxes[index]->setRange(-1.0e9, 1.0e9);
        boxes[index]->setDecimals(3);
        boxes[index]->setSuffix(suffix);
        boxes[index]->setMinimumWidth(90);
        guard_.install(boxes[index]);
        fields->addWidget(boxes[index]);
    }
    addRow(grid, row, caption, fields);
}

} // namespace robotstudio

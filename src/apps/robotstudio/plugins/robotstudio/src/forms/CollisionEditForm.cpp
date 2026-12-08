#include "CollisionEditForm.hpp"

#include <functional>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

CollisionEditForm::CollisionEditForm(QWidget* parent)
  : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(8, 4, 8, 4);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(1, 1);

    int   row   = 0;
    shape_      = new QComboBox(this);
    shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Box")));
    shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Cylinder")));
    shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Sphere")));
    auto* shape_row = new QHBoxLayout();
    shape_row->addWidget(shape_, 1);
    addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Shape"), shape_row);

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

    // The sentence that names what the three numbers mean; a second row of captions would repeat this one.
    hint_ = new QLabel(this);
    hint_->setWordWrap(true);
    hint_->setEnabled(false); // muted: a hint, not a control
    grid->addWidget(hint_, row, 1);
    ++row;

    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Offset"), offset_, QStringLiteral(" mm"));
    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Rotation"), rotation_, QStringLiteral(" °"));

    add_          = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Add collision body")), this);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(add_);
    grid->addLayout(buttons, row, 0, 1, 2);
    grid->setRowStretch(++row, 1);

    QObject::connect(shape_, &QComboBox::currentIndexChanged, this, [this](int) { updateShapeFields(); });
    QObject::connect(add_, &QPushButton::clicked, this, [this]() { add(); });

    size_[0]->setValue(100.0);
    size_[1]->setValue(100.0);
    size_[2]->setValue(100.0);
    updateShapeFields();
    setEditable(false);
}

void CollisionEditForm::setEditable(bool editable)
{
    editable_ = editable;
    shape_->setEnabled(editable);
    for (QDoubleSpinBox* box : size_) {
        box->setEnabled(false); // updateShapeFields() decides which of them the primitive reads
    }
    for (QDoubleSpinBox* box : offset_) {
        box->setEnabled(editable);
    }
    for (QDoubleSpinBox* box : rotation_) {
        box->setEnabled(editable);
    }
    add_->setEnabled(editable);
    updateShapeFields();
    setEnabled(editable);
}

robotstudio::kit::CollisionSpec CollisionEditForm::spec() const
{
    robotstudio::kit::CollisionSpec spec;
    spec.shape    = shape();
    spec.size     = { size_[0]->value(), size_[1]->value(), size_[2]->value() };
    spec.offset   = { offset_[0]->value(), offset_[1]->value(), offset_[2]->value() };
    spec.rotation = { rotation_[0]->value(), rotation_[1]->value(), rotation_[2]->value() };
    return spec;
}

robotstudio::kit::CollisionShape CollisionEditForm::shape() const
{
    switch (shape_->currentIndex()) {
        case 1:
            return robotstudio::kit::CollisionShape::Cylinder;
        case 2:
            return robotstudio::kit::CollisionShape::Sphere;
        case 0:
        default:
            return robotstudio::kit::CollisionShape::Box;
    }
}

void CollisionEditForm::setShape(robotstudio::kit::CollisionShape shape)
{
    shape_->setCurrentIndex(shape == robotstudio::kit::CollisionShape::Cylinder
                              ? 1
                              : (shape == robotstudio::kit::CollisionShape::Sphere ? 2 : 0));
}

void CollisionEditForm::setSize(double x, double y, double z)
{
    size_[0]->setValue(x);
    size_[1]->setValue(y);
    size_[2]->setValue(z);
}

void CollisionEditForm::setOffset(double x, double y, double z)
{
    offset_[0]->setValue(x);
    offset_[1]->setValue(y);
    offset_[2]->setValue(z);
}

void CollisionEditForm::setRotation(double x, double y, double z)
{
    rotation_[0]->setValue(x);
    rotation_[1]->setValue(y);
    rotation_[2]->setValue(z);
}

bool CollisionEditForm::add()
{
    if (!editable_ || !on_add) {
        return false;
    }
    on_add();
    return true;
}

void CollisionEditForm::addRow(QGridLayout& grid, int& row, const vn::String& caption, QLayout* fields)
{
    grid.addWidget(new QLabel(productText(caption), grid.parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
    grid.addLayout(fields, row, 1);
    ++row;
}

void CollisionEditForm::addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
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

void CollisionEditForm::updateShapeFields()
{
    const robotstudio::kit::CollisionShape chosen   = shape();
    const bool                            box      = chosen == robotstudio::kit::CollisionShape::Box;
    const bool                            cylinder = chosen == robotstudio::kit::CollisionShape::Cylinder;

    size_[0]->setEnabled(editable_);
    size_[1]->setEnabled(editable_ && (box || cylinder));
    size_[2]->setEnabled(editable_ && box);

    // One literal per branch, not a conditional inside translate(): the catalogue is extracted from what the call
    // states, and a conditional would leave two of these names untranslatable.
    size_[0]->setToolTip(productText(box ? vn::appfw::translate(u8"robotstudio", u8"Width (mm)")
                                           : vn::appfw::translate(u8"robotstudio", u8"Radius (mm)")));
    size_[1]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Height (mm)")));
    size_[2]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Depth (mm)")));

    const vn::String hint = box ? vn::appfw::translate(u8"robotstudio", u8"Box: width \u00d7 height \u00d7 depth")
                                : (cylinder ? vn::appfw::translate(u8"robotstudio", u8"Cylinder: radius and height")
                                            : vn::appfw::translate(u8"robotstudio", u8"Sphere: one radius"));
    hint_->setText(productText(hint));
}

} // namespace robotstudio

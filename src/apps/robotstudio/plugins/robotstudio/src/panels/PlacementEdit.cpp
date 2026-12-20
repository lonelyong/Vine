#include "PlacementEdit.hpp"

#include <QDoubleSpinBox>
#include <QLabel>
#include <QString>

#include <vine/appfw/Translation.hpp>
#include <vine/math/Vector3.hpp>

#include "ProductText.hpp"
#include "ui_PlacementEdit.h"

namespace robotstudio
{

PlacementEdit::PlacementEdit(QWidget* parent)
  : QWidget(parent)
  , ui_(new Ui::PlacementEdit)
{
    ui_->setupUi(this);

    // The axis letters are symbols, not words: "X" reads the same in every catalogue. Roll, pitch and yaw are words
    // and are translated.
    ui_->XLabel->setText(QStringLiteral("X"));
    ui_->YLabel->setText(QStringLiteral("Y"));
    ui_->ZLabel->setText(QStringLiteral("Z"));
    ui_->RollLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Roll")));
    ui_->PitchLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Pitch")));
    ui_->YawLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Yaw")));

    for (QDoubleSpinBox* const box : { ui_->XSpin, ui_->YSpin, ui_->ZSpin }) {
        box->setRange(-1.0e9, 1.0e9);
        box->setDecimals(3);
        box->setSuffix(QStringLiteral(" mm"));
        box->setMinimumWidth(90);
        guard_.install(box);
    }
    for (QDoubleSpinBox* const box : { ui_->RollSpin, ui_->PitchSpin, ui_->YawSpin }) {
        box->setRange(-1.0e6, 1.0e6);
        box->setDecimals(3);
        box->setSuffix(QStringLiteral(" °"));
        box->setMinimumWidth(90);
        guard_.install(box);
    }

    // A commit, not a keystroke: one typed value is one edit of the definition behind the field.
    for (QDoubleSpinBox* const box :
         { ui_->XSpin, ui_->YSpin, ui_->ZSpin, ui_->RollSpin, ui_->PitchSpin, ui_->YawSpin }) {
        QObject::connect(box, &QDoubleSpinBox::editingFinished, this, [this]() {
            if (on_edited) {
                on_edited();
            }
        });
    }

    setEditable(false);
}

PlacementEdit::~PlacementEdit()
{
    delete ui_;
}

void PlacementEdit::setOffset(double x, double y, double z)
{
    ui_->XSpin->setValue(x);
    ui_->YSpin->setValue(y);
    ui_->ZSpin->setValue(z);
}

void PlacementEdit::setRotation(double x, double y, double z)
{
    ui_->RollSpin->setValue(x);
    ui_->PitchSpin->setValue(y);
    ui_->YawSpin->setValue(z);
}

vn::math::Vec3d PlacementEdit::offset() const
{
    return { ui_->XSpin->value(), ui_->YSpin->value(), ui_->ZSpin->value() };
}

vn::math::Vec3d PlacementEdit::rotation() const
{
    return { ui_->RollSpin->value(), ui_->PitchSpin->value(), ui_->YawSpin->value() };
}

void PlacementEdit::setEditable(bool editable)
{
    for (QDoubleSpinBox* const box :
         { ui_->XSpin, ui_->YSpin, ui_->ZSpin, ui_->RollSpin, ui_->PitchSpin, ui_->YawSpin }) {
        box->setEnabled(editable);
    }
}

} // namespace robotstudio

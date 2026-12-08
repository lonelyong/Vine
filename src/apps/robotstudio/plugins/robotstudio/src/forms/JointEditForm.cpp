#include "JointEditForm.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <functional>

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
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "JointUnits.hpp"
#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

JointEditForm::JointEditForm(QWidget* parent)
  : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(8, 8, 8, 8);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);

    int row = 0;
    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Axis"), axis_, QString(), -1.0e6, 1.0e6,
              kAxisDecimals);

    lower_ = new QDoubleSpinBox(this);
    upper_ = new QDoubleSpinBox(this);
    for (QDoubleSpinBox* box : { lower_, upper_ }) {
        box->setRange(-1.0e9, 1.0e9);
        box->setDecimals(3);
        box->setMinimumWidth(110);
        guard_.install(box);
    }
    auto* limits_row = new QHBoxLayout();
    limits_row->addWidget(lower_);
    limits_row->addWidget(upper_);
    addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Limits"), limits_row);

    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Origin position"), position_, QStringLiteral(" mm"),
              -1.0e9, 1.0e9, 3);
    addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Origin rotation"), rotation_, QStringLiteral(" °"),
              -1.0e6, 1.0e6, 3);

    apply_        = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply joint")), this);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(apply_);
    grid->addLayout(buttons, row, 0, 1, 2);
    ++row;
    grid->setRowStretch(row, 1);

    QObject::connect(apply_, &QPushButton::clicked, this, [this]() {
        if (on_apply) {
            on_apply();
        }
    });

    clear();
}

void JointEditForm::setJoint(const vn::robotics::workcell::Joint* joint, bool editable)
{
    applyBaseline(joint, editable, false);
}

void JointEditForm::rebase(const vn::robotics::workcell::Joint* joint, bool editable)
{
    applyBaseline(joint, editable, true);
}

void JointEditForm::clear()
{
    joint_          = nullptr;
    joint_editable_ = false;
    limits_unit_    = jointUnits(vn::robotics::kinematics::DofType::RevoluteJoint);
    for (QDoubleSpinBox* box : { axis_[0], axis_[1], axis_[2], lower_, upper_, position_[0], position_[1], position_[2],
                                 rotation_[0], rotation_[1], rotation_[2] }) {
        box->setValue(0.0);
        box->setEnabled(false);
    }
    apply_->setEnabled(false);
    setEnabled(false);
}

void JointEditForm::setLimits(double lower, double upper)
{
    lower_->setValue(lower);
    upper_->setValue(upper);
}

void JointEditForm::setAxis(double x, double y, double z)
{
    axis_[0]->setValue(x);
    axis_[1]->setValue(y);
    axis_[2]->setValue(z);
}

robotstudio::kit::JointSpec JointEditForm::jointValue() const
{
    robotstudio::kit::JointSpec spec = initial_;
    if (joint_ == nullptr) {
        return spec;
    }
    if (axisChanged()) {
        spec.axis = { axis_[0]->value(), axis_[1]->value(), axis_[2]->value() };
    }
    if (lowerChanged()) {
        spec.lower = limits_unit_.toModel(lower_->value());
    }
    if (upperChanged()) {
        spec.upper = limits_unit_.toModel(upper_->value());
    }
    if (offsetChanged()) {
        spec.offset = { position_[0]->value(), position_[1]->value(), position_[2]->value() };
    }
    if (rotationChanged()) {
        spec.rotation = { rotation_[0]->value(), rotation_[1]->value(), rotation_[2]->value() };
    }
    return spec;
}

void JointEditForm::addRow(QGridLayout& grid, int& row, const vn::String& caption, QLayout* fields)
{
    grid.addWidget(new QLabel(productText(caption), grid.parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
    grid.addLayout(fields, row, 1);
    ++row;
}

void JointEditForm::addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
                              const QString& suffix, double minimum, double maximum, int decimals)
{
    auto* fields = new QHBoxLayout();
    for (int index = 0; index < 3; ++index) {
        boxes[index] = new QDoubleSpinBox(grid.parentWidget());
        boxes[index]->setRange(minimum, maximum);
        boxes[index]->setDecimals(decimals);
        boxes[index]->setSuffix(suffix);
        boxes[index]->setMinimumWidth(90);
        guard_.install(boxes[index]);
        fields->addWidget(boxes[index]);
    }
    addRow(grid, row, caption, fields);
}

void JointEditForm::applyBaseline(const vn::robotics::workcell::Joint* joint, bool editable, bool keep_edits)
{
    const std::size_t dof = joint != nullptr ? joint->dofInfos().size() : 0;
    const bool        revolute =
      dof == 1 && joint->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint;
    const UnitSpec unit = jointUnits(revolute ? vn::robotics::kinematics::DofType::RevoluteJoint
                                              : vn::robotics::kinematics::DofType::PrismaticJoint);
    const bool     same_unit = std::abs(unit.scale - limits_unit_.scale) < 1.0e-12;

    const double        old_axis[3]     = { initial_.axis.x, initial_.axis.y, initial_.axis.z };
    const double        old_offset[3]   = { initial_.offset.x, initial_.offset.y, initial_.offset.z };
    const double        old_rotation[3] = { initial_.rotation.x, initial_.rotation.y, initial_.rotation.z };
    std::array<bool, 3> keep_axis{};
    std::array<bool, 3> keep_offset{};
    std::array<bool, 3> keep_rotation{};
    bool                keep_lower = false;
    bool                keep_upper = false;
    if (keep_edits) {
        for (int index = 0; index < 3; ++index) {
            keep_axis[index]     = std::abs(axis_[index]->value() - old_axis[index]) > kAxisTolerance;
            keep_offset[index]   = std::abs(position_[index]->value() - old_offset[index]) > kPoseTolerance;
            keep_rotation[index] = std::abs(rotation_[index]->value() - old_rotation[index]) > kPoseTolerance;
        }
        keep_lower = same_unit && std::abs(lower_->value() - limits_unit_.toDisplay(initial_.lower)) > kLimitTolerance;
        keep_upper = same_unit && std::abs(upper_->value() - limits_unit_.toDisplay(initial_.upper)) > kLimitTolerance;
    }

    joint_          = joint;
    initial_        = joint != nullptr ? robotstudio::kit::jointSpec(*joint) : robotstudio::kit::JointSpec{};
    limits_unit_    = unit;
    joint_editable_ = editable && joint != nullptr && dof <= 1;

    const bool movable = dof == 1;
    for (QDoubleSpinBox* box : axis_) {
        box->setEnabled(movable);
    }
    lower_->setEnabled(movable);
    upper_->setEnabled(movable);
    for (QDoubleSpinBox* box : position_) {
        box->setEnabled(joint_editable_);
    }
    for (QDoubleSpinBox* box : rotation_) {
        box->setEnabled(joint_editable_);
    }
    apply_->setEnabled(joint_editable_);
    setEnabled(true);

    // The limit fields follow the joint type's unit; the pose fields are always millimetres and degrees, because a
    // placement is geometric whatever the joint turns or slides about.
    lower_->setDecimals(unit.decimals);
    upper_->setDecimals(unit.decimals);
    lower_->setSuffix(unit.suffix);
    upper_->setSuffix(unit.suffix);

    const double new_axis[3]     = { initial_.axis.x, initial_.axis.y, initial_.axis.z };
    const double new_offset[3]   = { initial_.offset.x, initial_.offset.y, initial_.offset.z };
    const double new_rotation[3] = { initial_.rotation.x, initial_.rotation.y, initial_.rotation.z };
    for (int index = 0; index < 3; ++index) {
        if (!keep_axis[index]) {
            axis_[index]->setValue(new_axis[index]);
        }
        if (!keep_offset[index]) {
            position_[index]->setValue(new_offset[index]);
        }
        if (!keep_rotation[index]) {
            rotation_[index]->setValue(new_rotation[index]);
        }
    }
    if (!keep_lower) {
        lower_->setValue(unit.toDisplay(initial_.lower));
    }
    if (!keep_upper) {
        upper_->setValue(unit.toDisplay(initial_.upper));
    }
}

bool JointEditForm::axisChanged() const
{
    const double baseline[3] = { initial_.axis.x, initial_.axis.y, initial_.axis.z };
    for (int index = 0; index < 3; ++index) {
        if (std::abs(axis_[index]->value() - baseline[index]) > kAxisTolerance) {
            return true;
        }
    }
    return false;
}

bool JointEditForm::lowerChanged() const
{
    return std::abs(lower_->value() - limits_unit_.toDisplay(initial_.lower)) > kLimitTolerance;
}

bool JointEditForm::upperChanged() const
{
    return std::abs(upper_->value() - limits_unit_.toDisplay(initial_.upper)) > kLimitTolerance;
}

bool JointEditForm::limitsChanged() const
{
    return lowerChanged() || upperChanged();
}

bool JointEditForm::offsetChanged() const
{
    const double baseline[3] = { initial_.offset.x, initial_.offset.y, initial_.offset.z };
    for (int index = 0; index < 3; ++index) {
        if (std::abs(position_[index]->value() - baseline[index]) > kPoseTolerance) {
            return true;
        }
    }
    return false;
}

bool JointEditForm::rotationChanged() const
{
    const double baseline[3] = { initial_.rotation.x, initial_.rotation.y, initial_.rotation.z };
    for (int index = 0; index < 3; ++index) {
        if (std::abs(rotation_[index]->value() - baseline[index]) > kPoseTolerance) {
            return true;
        }
    }
    return false;
}

} // namespace robotstudio

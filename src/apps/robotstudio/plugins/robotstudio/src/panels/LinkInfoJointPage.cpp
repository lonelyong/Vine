#include "LinkInfoJointPage.hpp"

#include <cmath>
#include <cstddef>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>

#include "FieldValue.hpp"
#include "PlacementEdit.hpp"
#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The unit one joint's values are stated in: degrees for a revolute joint, millimetres for any other.
 *
 * @param joint The joint; null states the product's default precision for a page with no joint.
 * @return The unit.
 */
UnitSpec jointUnit(const vn::robotics::workcell::Joint* joint)
{
    const bool revolute =
      joint == nullptr ||
      (joint->dofInfos().size() == 1 &&
       joint->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint);
    return jointUnits(revolute ? vn::robotics::kinematics::DofType::RevoluteJoint
                               : vn::robotics::kinematics::DofType::PrismaticJoint);
}

} // namespace

LinkInfoJointPage::LinkInfoJointPage(const Widgets& widgets)
  : widgets_(widgets)
{
    QWidget* const group = widgets_.pose_group;
    pose_edit_           = new PlacementEdit(group);
    static_cast<QVBoxLayout*>(group->layout())->addWidget(pose_edit_);
    pose_edit_->on_edited = [this]() {
        if (on_edited) {
            on_edited();
        }
    };

    for (QDoubleSpinBox* const box : { widgets_.axis_x, widgets_.axis_y, widgets_.axis_z }) {
        box->setRange(-1.0e6, 1.0e6);
        box->setDecimals(kAxisDecimals);
        box->setMinimumWidth(90);
        guard_.install(box);
    }
    for (QDoubleSpinBox* const box : { widgets_.lower, widgets_.upper }) {
        box->setRange(-1.0e9, 1.0e9);
        box->setDecimals(3);
        box->setMinimumWidth(110);
        guard_.install(box);
    }
    for (QDoubleSpinBox* const box : { widgets_.velocity, widgets_.acceleration }) {
        box->setRange(0.0, 1.0e9);
        box->setDecimals(3);
        box->setMinimumWidth(110);
        guard_.install(box);
    }

    // A commit, not a keystroke: one typed value is one `set_joint`, and only the groups a user changed are stated.
    for (QDoubleSpinBox* const box :
         { widgets_.axis_x, widgets_.axis_y, widgets_.axis_z, widgets_.lower, widgets_.upper, widgets_.velocity,
           widgets_.acceleration }) {
        QObject::connect(box, &QDoubleSpinBox::editingFinished, box, [this]() {
            if (on_edited) {
                on_edited();
            }
        });
    }
}

void LinkInfoJointPage::stateChoices(const vn::robotics::workcell::Device& device,
                             const vn::robotics::workcell::Joint* joint)
{
    if (joint == nullptr) {
        clearChoices();
        return;
    }

    // The kind field states the kinds creation makes (`add_link`'s choices) and keeps any other kind a loaded package
    // carries, so the field never has to round a value to a neighbour it is not.
    const QString kind = jointKindText(*joint);
    widgets_.type->clear();
    for (const vn::robotics::kinematics::FrameType type : { vn::robotics::kinematics::FrameType::Fixed,
                                                            vn::robotics::kinematics::FrameType::RevoluteJoint,
                                                            vn::robotics::kinematics::FrameType::PrismaticJoint }) {
        widgets_.type->addItem(jointKindText(type));
    }
    if (widgets_.type->findText(kind) < 0) {
        widgets_.type->addItem(kind);
    }
    widgets_.type->setCurrentIndex(widgets_.type->findText(kind));

    // The parent field offers the definition's links and states the one the carrier joint hangs from.
    const QString parent = productText(joint->parentLink() != nullptr ? joint->parentLink()->name() : vn::String());
    widgets_.parent_link->clear();
    for (const vn::raw_ptr<vn::robotics::workcell::Link> link : device.links()) {
        if (link != nullptr) {
            widgets_.parent_link->addItem(productText(link->name()));
        }
    }
    if (!parent.isEmpty() && widgets_.parent_link->findText(parent) < 0) {
        widgets_.parent_link->addItem(parent);
    }
    widgets_.parent_link->setCurrentIndex(widgets_.parent_link->findText(parent));

    widgets_.type_label->show();
    widgets_.parent_link_label->show();
    widgets_.type->show();
    widgets_.parent_link->show();
}

void LinkInfoJointPage::stateFields(const vn::robotics::workcell::Joint* joint, bool editable, bool keep_edits)
{
    const UnitSpec units = jointUnit(joint);

    // WHAT COUNTS AS A DRAFT IS READ AGAINST THE OLD BASELINE, BEFORE IT MOVES: the fields are compared with what the
    // definition stated when they were filled, not with what it states now (`2.31`, `P14`).
    const Draft drafts = keep_edits ? draft(units) : Draft{};

    joint_          = joint;
    initial_        = joint != nullptr ? robotstudio::kit::jointSpec(*joint) : robotstudio::kit::JointSpec{};
    unit_           = units;
    editable_       = editable && joint != nullptr && joint->dofInfos().size() <= 1;

    stateEnablement();
    restate(drafts);
}

void LinkInfoJointPage::clear()
{
    clearChoices();
    stateFields(nullptr, false, false);
}

robotstudio::kit::JointSpec LinkInfoJointPage::spec() const
{
    robotstudio::kit::JointSpec value = initial_;
    if (joint_ == nullptr) {
        return value;
    }
    const Delta changed = delta();
    if (changed.axis) {
        value.axis = typedAxis();
    }
    if (changed.offset) {
        value.offset = pose_edit_->offset();
    }
    if (changed.rotation) {
        value.rotation = pose_edit_->rotation();
    }
    if (changed.lower) {
        value.lower = unit_.toModel(widgets_.lower->value());
    }
    if (changed.upper) {
        value.upper = unit_.toModel(widgets_.upper->value());
    }
    if (changed.velocity) {
        value.velocity_limit = unit_.toModel(widgets_.velocity->value());
    }
    if (changed.acceleration) {
        value.acceleration_limit = unit_.toModel(widgets_.acceleration->value());
    }
    return value;
}

LinkInfoJointPage::Delta LinkInfoJointPage::delta() const
{
    Delta changed;
    if (joint_ == nullptr) {
        return changed;
    }
    changed.axis       = tripleDiffers(typedAxis(), initial_.axis, kAxisTolerance);
    changed.offset     = tripleDiffers(pose_edit_->offset(), initial_.offset, kFieldTolerance);
    changed.rotation   = tripleDiffers(pose_edit_->rotation(), initial_.rotation, kFieldTolerance);
    changed.lower      = differs(widgets_.lower->value(), unit_.toDisplay(initial_.lower), kFieldTolerance);
    changed.upper      = differs(widgets_.upper->value(), unit_.toDisplay(initial_.upper), kFieldTolerance);
    changed.velocity   = differs(widgets_.velocity->value(), unit_.toDisplay(initial_.velocity_limit), kFieldTolerance);
    changed.acceleration =
      differs(widgets_.acceleration->value(), unit_.toDisplay(initial_.acceleration_limit), kFieldTolerance);
    return changed;
}

const QComboBox* LinkInfoJointPage::choice(const char* caption) const
{
    const QString wanted = productText(vn::appfw::translate("robotstudio", caption));
    if (widgets_.type_label->text() == wanted) {
        return widgets_.type;
    }
    if (widgets_.parent_link_label->text() == wanted) {
        return widgets_.parent_link;
    }
    return nullptr;
}

QString LinkInfoJointPage::choiceText(const char* caption) const
{
    const QComboBox* const field = choice(caption);
    return field != nullptr ? field->currentText() : QString();
}

bool LinkInfoJointPage::choiceVisible(const char* caption) const
{
    const QComboBox* const field = choice(caption);
    return field != nullptr && !field->isHidden();
}

void LinkInfoJointPage::putLimits(double lower, double upper)
{
    widgets_.lower->setValue(lower);
    widgets_.upper->setValue(upper);
}

void LinkInfoJointPage::putVelocity(double value)
{
    widgets_.velocity->setValue(value);
}

void LinkInfoJointPage::putAcceleration(double value)
{
    widgets_.acceleration->setValue(value);
}

void LinkInfoJointPage::putAxis(double x, double y, double z)
{
    widgets_.axis_x->setValue(x);
    widgets_.axis_y->setValue(y);
    widgets_.axis_z->setValue(z);
}

void LinkInfoJointPage::clearChoices()
{
    widgets_.type_label->hide();
    widgets_.parent_link_label->hide();
    widgets_.type->hide();
    widgets_.parent_link->hide();
    widgets_.type->clear();
    widgets_.parent_link->clear();
}

LinkInfoJointPage::Draft LinkInfoJointPage::draft(const UnitSpec& units) const
{
    // A CHANGED UNIT IS NOT A DRAFT: a limit typed in degrees does not mean the same thing in another unit, so a joint
    // whose type changed drops the typed limit instead of re-reading it (`2.31`).
    const bool same_unit = std::abs(units.scale - unit_.scale) < 1.0e-12;

    Draft drafts;
    for (int index = 0; index < 3; ++index) {
        drafts.axis[index] = differs(axisAt(index)->value(), componentOf(initial_.axis, index), kAxisTolerance);
        drafts.offset[index] =
          differs(componentOf(pose_edit_->offset(), index), componentOf(initial_.offset, index), kFieldTolerance);
        drafts.rotation[index] = differs(componentOf(pose_edit_->rotation(), index),
                                         componentOf(initial_.rotation, index), kFieldTolerance);
    }
    drafts.lower = same_unit && differs(widgets_.lower->value(), unit_.toDisplay(initial_.lower), kFieldTolerance);
    drafts.upper = same_unit && differs(widgets_.upper->value(), unit_.toDisplay(initial_.upper), kFieldTolerance);
    drafts.velocity =
      same_unit && differs(widgets_.velocity->value(), unit_.toDisplay(initial_.velocity_limit), kFieldTolerance);
    drafts.acceleration =
      same_unit && differs(widgets_.acceleration->value(), unit_.toDisplay(initial_.acceleration_limit), kFieldTolerance);
    return drafts;
}

void LinkInfoJointPage::stateEnablement()
{
    const bool movable = joint_ != nullptr && joint_->dofInfos().size() == 1;
    const bool enabled = movable && editable_;
    const bool revolute =
      movable && joint_->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint;

    for (int index = 0; index < 3; ++index) {
        axisAt(index)->setEnabled(enabled);
    }
    pose_edit_->setEditable(editable_);
    for (QDoubleSpinBox* const box : { widgets_.lower, widgets_.upper, widgets_.velocity, widgets_.acceleration }) {
        box->setEnabled(enabled);
    }

    // The limit fields follow the joint type's unit; the pose fields are always millimetres and degrees, because a
    // placement is geometric whatever the joint turns or slides about.
    for (QDoubleSpinBox* const box : { widgets_.lower, widgets_.upper }) {
        box->setDecimals(unit_.decimals);
        box->setSuffix(unit_.suffix);
    }
    for (QDoubleSpinBox* const box : { widgets_.velocity, widgets_.acceleration }) {
        box->setDecimals(unit_.decimals);
    }
    widgets_.velocity->setSuffix(revolute ? QStringLiteral(" °/s") : QStringLiteral(" mm/s"));
    widgets_.acceleration->setSuffix(revolute ? QStringLiteral(" °/s²") : QStringLiteral(" mm/s²"));
}

void LinkInfoJointPage::restate(const Draft& drafts)
{
    for (int index = 0; index < 3; ++index) {
        if (!drafts.axis[index]) {
            axisAt(index)->setValue(componentOf(initial_.axis, index));
        }
    }

    // The six pose numbers are restated together, because the widget states one offset and one rotation.
    vn::math::Vec3d offset   = pose_edit_->offset();
    vn::math::Vec3d rotation = pose_edit_->rotation();
    for (int index = 0; index < 3; ++index) {
        if (!drafts.offset[index]) {
            componentOf(offset, index) = componentOf(initial_.offset, index);
        }
        if (!drafts.rotation[index]) {
            componentOf(rotation, index) = componentOf(initial_.rotation, index);
        }
    }
    pose_edit_->setOffset(offset.x, offset.y, offset.z);
    pose_edit_->setRotation(rotation.x, rotation.y, rotation.z);

    if (!drafts.lower) {
        widgets_.lower->setValue(unit_.toDisplay(initial_.lower));
    }
    if (!drafts.upper) {
        widgets_.upper->setValue(unit_.toDisplay(initial_.upper));
    }
    if (!drafts.velocity) {
        widgets_.velocity->setValue(unit_.toDisplay(initial_.velocity_limit));
    }
    if (!drafts.acceleration) {
        widgets_.acceleration->setValue(unit_.toDisplay(initial_.acceleration_limit));
    }
}

QDoubleSpinBox* LinkInfoJointPage::axisAt(int index) const
{
    return index == 0 ? widgets_.axis_x : index == 1 ? widgets_.axis_y : widgets_.axis_z;
}

vn::math::Vec3d LinkInfoJointPage::typedAxis() const
{
    return { widgets_.axis_x->value(), widgets_.axis_y->value(), widgets_.axis_z->value() };
}

} // namespace robotstudio

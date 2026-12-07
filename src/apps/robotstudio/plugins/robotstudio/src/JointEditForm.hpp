#pragma once

#include <array>
#include <cmath>
#include <functional>

#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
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

/**
 * @brief The editable state of the joint that carries one link: its axis, limits and placement.
 *
 * @details
 * - ITS SUBJECT IS ONE JOINT, which is why it sits on the Joint page beside the joint's own facts: a name and a parent
 *   belong to the link (`LinkIdentityForm`), so this form states nothing about them (`G1`, `G12`).
 * - THE VALUES ARE THE REFERENCE BUILDER'S JOINT TAB: the joint's fixed transform as offset + extrinsic-XYZ rotation,
 *   its motion axis and its limits, in the unit the joint type is taught in (degrees for a revolute joint, millimetres
 *   for a prismatic one). The model stores radians, so the form converts on both sides (`2.29`).
 * - A FIXED JOINT EDITS ITS POSE ONLY: it carries no axis and no limits, and the fields that would state one are
 *   disabled. A joint with more than one degree of freedom disables the whole group: one axis/limit pair cannot
 *   describe it (`G4`).
 * - A REFUSAL IS THE PANEL'S: this widget states values and calls `on_apply`; the panel dispatches `set_joint` and
 *   reseeds the fields when the kit refuses (`C8`).
 */
class JointEditForm final : public QWidget {
  public:
    /**
     * @brief Builds the fields; nothing is shown until `setJoint()`.
     *
     * @param parent Passed to the widget; a dock re-parents it when it takes the panel over.
     */
    explicit JointEditForm(QWidget* parent = nullptr)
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

        apply_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply joint")), this);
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

  public:
    /// Fired when the user commits the joint fields.
    std::function<void()> on_apply;

    /**
     * @brief Fills the form from the joint that carries the shown link, dropping what the fields held.
     *
     * @param joint    The joint to state; null for a link that hangs on none.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     */
    void setJoint(const vn::robotics::workcell::Joint* joint, bool editable)
    {
        applyBaseline(joint, editable, false);
    }

    /**
     * @brief Brings the form to a new baseline without discarding what the user typed.
     *
     * @param joint    The joint to state; null for a link that hangs on none.
     * @param editable Whether this document IS the definition.
     */
    void rebase(const vn::robotics::workcell::Joint* joint, bool editable)
    {
        applyBaseline(joint, editable, true);
    }

    /// Disables and clears the form: there is no joint to show.
    void clear()
    {
        joint_          = nullptr;
        joint_editable_ = false;
        limits_unit_    = jointUnits(vn::robotics::kinematics::DofType::RevoluteJoint);
        for (QDoubleSpinBox* box : { axis_[0], axis_[1], axis_[2], lower_, upper_, position_[0], position_[1],
                                     position_[2], rotation_[0], rotation_[1], rotation_[2] }) {
            box->setValue(0.0);
            box->setEnabled(false);
        }
        apply_->setEnabled(false);
        setEnabled(false);
    }

    /**
     * @brief Puts the joint's limits into the fields without committing them (a case drives what a user types).
     *
     * @param lower The lower limit, in the joint's own display unit.
     * @param upper The upper limit, in the joint's own display unit.
     */
    void setLimits(double lower, double upper)
    {
        lower_->setValue(lower);
        upper_->setValue(upper);
    }

    /**
     * @brief Puts the joint's axis into the fields without committing it.
     *
     * @param x The axis' x component.
     * @param y The axis' y component.
     * @param z The axis' z component.
     */
    void setAxis(double x, double y, double z)
    {
        axis_[0]->setValue(x);
        axis_[1]->setValue(y);
        axis_[2]->setValue(z);
    }

    /// Whether any joint field differs from the state the form was filled with.
    [[nodiscard]] bool jointChanged() const
    {
        return joint_editable_ && joint_ != nullptr &&
               (axisChanged() || limitsChanged() || offsetChanged() || rotationChanged());
    }

    /// The joint the form currently edits, or null.
    [[nodiscard]] const vn::robotics::workcell::Joint* joint() const
    {
        return joint_;
    }

    /**
     * @brief The joint fields as a complete spec, with the limits converted back into the model's unit.
     *
     * @details
     * - ONLY A CHANGED FIELD IS REWRITTEN: an untouched field contributes the definition's exact value, so editing the
     *   axis cannot degrade a limit that the field only shows rounded (`G10`, `2.31`). A field group is all or nothing,
     *   because a vector's three fields are one value.
     *
     * @return The spec the command states.
     */
    [[nodiscard]] robotstudio::kit::JointSpec jointValue() const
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

  private:
    /**
     * @brief Adds one caption and one field row.
     *
     * @param grid    The form's grid.
     * @param row     The grid row to fill; advanced by the call.
     * @param caption The translated caption.
     * @param fields  The row's fields.
     */
    static void addRow(QGridLayout& grid, int& row, const vn::String& caption, QLayout* fields)
    {
        grid.addWidget(new QLabel(productText(caption), grid.parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
        grid.addLayout(fields, row, 1);
        ++row;
    }

    /**
     * @brief Adds one caption and three number fields.
     *
     * @param grid     The form's grid.
     * @param row      The grid row to fill; advanced by the call.
     * @param caption  The translated caption.
     * @param boxes    Receives the three fields.
     * @param suffix   The unit appended to every field.
     * @param minimum  The smallest accepted value.
     * @param maximum  The largest accepted value.
     * @param decimals The digits the fields show.
     */
    void addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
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

    /**
     * @brief Fills the form from the joint, keeping the fields the user changed when asked to.
     *
     * @details
     * - EVERY FIELD IS ENABLED FROM THE SUBJECT, NEVER FROM ITS OWN HISTORY: a joint with no degree of freedom states a
     *   pose only, a multi-degree-of-freedom joint states nothing (one axis/limit pair cannot describe it, `G4`), and a
     *   scene's device states nothing at all.
     * - A CHANGED UNIT IS NOT A DRAFT: a limit typed in degrees does not mean the same thing in another unit, so a
     *   joint whose degree-of-freedom type changed drops the typed limit.
     *
     * @param joint      The joint to state; null for no joint.
     * @param editable   Whether this document IS the definition.
     * @param keep_edits true to leave a field the user changed alone.
     */
    void applyBaseline(const vn::robotics::workcell::Joint* joint, bool editable, bool keep_edits)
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

    /// Whether the axis field group differs from the definition's.
    [[nodiscard]] bool axisChanged() const
    {
        const double baseline[3] = { initial_.axis.x, initial_.axis.y, initial_.axis.z };
        for (int index = 0; index < 3; ++index) {
            if (std::abs(axis_[index]->value() - baseline[index]) > kAxisTolerance) {
                return true;
            }
        }
        return false;
    }

    /// Whether the lower limit field differs from the definition's.
    [[nodiscard]] bool lowerChanged() const
    {
        return std::abs(lower_->value() - limits_unit_.toDisplay(initial_.lower)) > kLimitTolerance;
    }

    /// Whether the upper limit field differs from the definition's.
    [[nodiscard]] bool upperChanged() const
    {
        return std::abs(upper_->value() - limits_unit_.toDisplay(initial_.upper)) > kLimitTolerance;
    }

    /// Whether a limit field differs from the definition's.
    [[nodiscard]] bool limitsChanged() const
    {
        return lowerChanged() || upperChanged();
    }

    /// Whether the placement field group differs from the definition's.
    [[nodiscard]] bool offsetChanged() const
    {
        const double baseline[3] = { initial_.offset.x, initial_.offset.y, initial_.offset.z };
        for (int index = 0; index < 3; ++index) {
            if (std::abs(position_[index]->value() - baseline[index]) > kPoseTolerance) {
                return true;
            }
        }
        return false;
    }

    /// Whether the rotation field group differs from the definition's.
    [[nodiscard]] bool rotationChanged() const
    {
        const double baseline[3] = { initial_.rotation.x, initial_.rotation.y, initial_.rotation.z };
        for (int index = 0; index < 3; ++index) {
            if (std::abs(rotation_[index]->value() - baseline[index]) > kPoseTolerance) {
                return true;
            }
        }
        return false;
    }

  private:
    /// The precision the axis fields show, and the tolerance that decides whether one was edited.
    static constexpr int    kAxisDecimals  = 6;
    static constexpr double kAxisTolerance = 1.0e-6;
    /// The tolerance of a limit field, in the display unit.
    static constexpr double kLimitTolerance = 1.0e-3;
    /// The tolerance of a position (millimetres) or rotation (degrees) field.
    static constexpr double kPoseTolerance = 1.0e-3;

    QDoubleSpinBox* axis_[3]{};
    QDoubleSpinBox* lower_{ nullptr };
    QDoubleSpinBox* upper_{ nullptr };
    QDoubleSpinBox* position_[3]{};
    QDoubleSpinBox* rotation_[3]{};
    QPushButton*    apply_{ nullptr };

    robotstudio::kit::JointSpec           initial_;
    /// The unit the limit fields are stated in; follows the joint's type.
    UnitSpec                              limits_unit_;
    const vn::robotics::workcell::Joint*  joint_{ nullptr };
    bool                                  joint_editable_{ false };
    /// Swallows the wheel over every numeric field: a scroll through the dock never edits a definition draft.
    WheelGuard                            guard_;
};

} // namespace robotstudio

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>

#include <QComboBox>
#include <QDoubleSpinBox>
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
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "JointUnits.hpp"
#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

/**
 * @brief The editable fields of one link: its name, and the joint that carries it (pose, axis, limits).
 *
 * @details
 * - THE FORM HOLDS NO MODEL: it fills itself from a link and a joint and answers the values its fields carry. The
 *   panel turns those values into a command; the command edits the definition (`C8`, `G1`).
 * - ITS VALUES ARE THE REFERENCE BUILDER'S JOINT TAB: the joint's fixed transform as offset + extrinsic-XYZ rotation,
 *   its motion axis and its limits, in the unit the joint type is taught in (degrees for a revolute joint, millimetres
 *   for a prismatic one). The model stores radians, so the form converts on both sides.
 * - A FIXED JOINT EDITS ITS POSE ONLY: it carries no axis and no limits, and the fields that would state one are
 *   disabled. A joint with more than one degree of freedom disables the whole joint group: one axis/limit pair cannot
 *   describe it (`G4`).
 * - THE PARENT ROW MOVES THE LINK IN THE CHAIN: it offers the device's other links and dispatches `set_link_parent`,
 *   so re-wiring is stated here and the kit keeps the no-cycle and base-link rules (`2.22`). The base link has no
 *   parent and the row is disabled for it.
 * - A CHANGE IS COMMITTED BY A BUTTON, NOT PER KEYSTROKE: one edit is one definition install and one content change
 *   (`C9`), and the form compares its fields with the values it was filled from, so pressing the button with nothing
 *   changed performs no edit at all.
 * - ITS OWN HEADER, BECAUSE IT IS ITS OWN WIDGET: the form is not the panel's private helper - it states a contract
 *   (fill it, ask whether a field changed, read a complete `JointSpec`) and the panel only connects its three
 *   callbacks, so the two types live in two headers (`G1`, `G12`).
 */
class LinkEditForm final : public QWidget {
  public:
    /// @brief Builds the fields; nothing is shown until `setLink()`.
    explicit LinkEditForm(QWidget* parent = nullptr)
      : QWidget(parent)
    {
        auto* grid = new QGridLayout(this);
        grid->setContentsMargins(0, 4, 0, 0);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);

        int row = 0;
        name_edit_ = new QLineEdit(this);
        rename_    = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Rename")), this);
        auto* name_row = new QHBoxLayout();
        name_row->addWidget(name_edit_, 1);
        name_row->addWidget(rename_);
        addRow(grid, row, vn::appfw::translate(u8"robotstudio", u8"Name"), name_row);

        parent_choice_ = new QComboBox(this);
        apply_parent_  = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply parent")), this);
        auto* parent_row = new QHBoxLayout();
        parent_row->addWidget(parent_choice_, 1);
        parent_row->addWidget(apply_parent_);
        addRow(grid, row, vn::appfw::translate(u8"robotstudio", u8"Parent link"), parent_row);

        addTriple(grid, row, vn::appfw::translate(u8"robotstudio", u8"Axis"), axis_, QString(), -1.0e6, 1.0e6,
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
        addRow(grid, row, vn::appfw::translate(u8"robotstudio", u8"Limits"), limits_row);

        addTriple(grid, row, vn::appfw::translate(u8"robotstudio", u8"Origin position"), position_, QStringLiteral(" mm"),
                  -1.0e9, 1.0e9, 3);
        addTriple(grid, row, vn::appfw::translate(u8"robotstudio", u8"Origin rotation"), rotation_, QStringLiteral(" °"),
                  -1.0e6, 1.0e6, 3);

        apply_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply joint")), this);
        auto* buttons = new QHBoxLayout();
        buttons->addStretch(1);
        buttons->addWidget(apply_);
        grid->addLayout(buttons, row, 0, 1, 2);
        ++row;
        grid->setRowStretch(row, 1);

        QObject::connect(rename_, &QPushButton::clicked, this, [this]() {
            if (on_rename) {
                on_rename();
            }
        });
        QObject::connect(apply_parent_, &QPushButton::clicked, this, [this]() {
            if (on_apply_parent) {
                on_apply_parent();
            }
        });
        QObject::connect(apply_, &QPushButton::clicked, this, [this]() {
            if (on_apply_joint) {
                on_apply_joint();
            }
        });

        clear();
    }

  public:
    /// Fired when the user commits the name field.
    std::function<void()> on_rename;
    /// Fired when the user commits the parent field.
    std::function<void()> on_apply_parent;
    /// Fired when the user commits the joint fields.
    std::function<void()> on_apply_joint;

    /**
     * @brief Fills the form from one link and the joint that carries it, dropping whatever the fields held.
     *
     * @param link     The link the builder surfaces name.
     * @param joint    The joint that carries it; null for the base link.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     * @param device   The device the link belongs to: its links are the parent combo's choices.
     */
    void setLink(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint, bool editable,
                 const vn::robotics::workcell::Device& device)
    {
        applyBaseline(link, joint, editable, device, false);
    }

    /**
     * @brief Brings the form to a new baseline without discarding what the user typed.
     *
     * @details
     * - A DEFINITION CHANGE IS NOT A REASON TO LOSE A DRAFT: another surface may commit an edit while this form holds a
     *   half-typed name or pose - the material panel's Apply, a reload, a link added elsewhere. A field that still holds
     *   the value the form filled it with follows the definition; a field the user changed is left alone, and the
     *   comparison baseline moves to the definition, so the next `nameChanged()` / `jointChanged()` is still honest
     *   (`G3`, `G11`).
     * - A CHANGED SHAPE IS NOT A DRAFT: only a joint with the same degree-of-freedom count and type keeps a typed
     *   limit, because a limit typed in degrees does not mean the same thing in another unit.
     *
     * @param link     The link the builder surfaces name.
     * @param joint    The joint that carries it; null for the base link.
     * @param editable Whether this document IS the definition.
     * @param device   The device the link belongs to.
     */
    void rebase(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint, bool editable,
                const vn::robotics::workcell::Device& device)
    {
        applyBaseline(link, joint, editable, device, true);
    }

    /**
     * @brief Puts one name into the field without committing it (a case drives the same path the button does).
     *
     * @param text The name to show.
     */
    void setNameText(const QString& text)
    {
        const QSignalBlocker blocker(name_edit_);
        name_edit_->setText(text);
    }

    /// Disables and clears the form: there is no link to show.
    void clear()
    {
        initial_name_.clear();
        joint_           = nullptr;
        joint_editable_  = false;
        parent_editable_ = false;
        initial_parent_.clear();
        limits_unit_ = jointUnits(vn::robotics::kinematics::DofType::RevoluteJoint);
        {
            const QSignalBlocker blocker(parent_choice_);
            parent_choice_->clear();
        }
        parent_choice_->setEnabled(false);
        apply_parent_->setEnabled(false);
        {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->clear();
        }
        for (QDoubleSpinBox* box : { axis_[0], axis_[1], axis_[2], lower_, upper_, position_[0], position_[1], position_[2],
                                      rotation_[0], rotation_[1], rotation_[2] }) {
            box->setValue(0.0);
        }
        name_edit_->setEnabled(false);
        rename_->setEnabled(false);
        setEnabled(false);
    }

    /// The name field's text, without surrounding whitespace.
    [[nodiscard]] QString nameText() const
    {
        return name_edit_->text().trimmed();
    }

    /// Whether the name field differs from the name the form was filled with.
    [[nodiscard]] bool nameChanged() const
    {
        return nameText() != initial_name_;
    }

    /// The parent combo's current text.
    [[nodiscard]] QString parentChoice() const
    {
        return parent_choice_->currentText();
    }

    /// Puts one name into the parent combo without committing it.
    void setParentChoice(const QString& name)
    {
        parent_choice_->setCurrentIndex(parent_choice_->findText(name));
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
     * @brief Puts the joint's axis into the fields without committing it (a case drives what a user types).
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

    /// Whether the parent combo differs from the parent the form was filled with.
    [[nodiscard]] bool parentChanged() const
    {
        return parent_editable_ && parentChoice() != initial_parent_;
    }

    /// Whether the shown link has a parent to change (the base link does not).
    [[nodiscard]] bool parentEditable() const
    {
        return parent_editable_;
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
     * @param row     The row to fill; advanced by the call.
     * @param caption The translated caption.
     * @param fields  The row's fields.
     */
    static void addRow(QGridLayout* grid, int& row, const vn::String& caption, QLayout* fields)
    {
        grid->addWidget(new QLabel(productText(caption), grid->parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
        grid->addLayout(fields, row, 1);
        ++row;
    }

    /**
     * @brief Adds one caption and three number fields.
     *
     * @param grid     The form's grid.
     * @param row      The row to fill; advanced by the call.
     * @param caption  The translated caption.
     * @param boxes    Receives the three fields.
     * @param suffix   The unit appended to every field.
     * @param minimum  The smallest accepted value.
     * @param maximum  The largest accepted value.
     * @param decimals The digits the fields show.
     */
    void addTriple(QGridLayout* grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3], const QString& suffix,
                   double minimum, double maximum, int decimals)
    {
        auto* fields = new QHBoxLayout();
        for (int index = 0; index < 3; ++index) {
            boxes[index] = new QDoubleSpinBox(this);
            boxes[index]->setRange(minimum, maximum);
            boxes[index]->setDecimals(decimals);
            boxes[index]->setSuffix(suffix);
            boxes[index]->setMinimumWidth(90);
            guard_.install(boxes[index]);
            fields->addWidget(boxes[index]);
        }
        addRow(grid, row, caption, fields);
    }

  private:
    /// The precision the axis fields show, and the tolerance that decides whether one was edited.
    static constexpr int    kAxisDecimals = 6;
    static constexpr double kAxisTolerance = 1.0e-6;
    /// The tolerance of a limit field, in the display unit.
    static constexpr double kLimitTolerance = 1.0e-3;
    /// The tolerance of a position (millimetres) or rotation (degrees) field.
    static constexpr double kPoseTolerance = 1.0e-3;

    /**
     * @brief Fills the form from one link and the joint that carries it.
     *
     * @details
     * - EVERY FIELD IS ENABLED FROM THE SUBJECT, NEVER FROM ITS OWN HISTORY: a joint with no degree of freedom states a
     *   pose only, a multi-degree-of-freedom joint states nothing (one axis/limit pair cannot describe it, `G4`), and a
     *   scene's device states nothing at all.
     * - `keep_edits` is the difference between "show another link" and "the definition changed under this form": only
     *   the second keeps what the user typed (`rebase()`).
     *
     * @param link       The link the builder surfaces name.
     * @param joint      The joint that carries it; null for the base link.
     * @param editable   Whether this document IS the definition.
     * @param device     The device whose links are the parent choices.
     * @param keep_edits true to leave a field the user changed alone.
     */
    void applyBaseline(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint,
                       bool editable, const vn::robotics::workcell::Device& device, bool keep_edits)
    {
        const std::size_t dof = joint != nullptr ? joint->dofInfos().size() : 0;
        const bool        revolute =
          dof == 1 && joint->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint;
        const UnitSpec unit = jointUnits(revolute ? vn::robotics::kinematics::DofType::RevoluteJoint
                                                  : vn::robotics::kinematics::DofType::PrismaticJoint);
        const bool same_unit = std::abs(unit.scale - limits_unit_.scale) < 1.0e-12;

        // What the fields hold now against the baseline they were filled from: a field that still matches is the
        // definition's, so it follows the definition; a field the user changed is theirs.
        const bool         keep_name   = keep_edits && name_edit_->text().trimmed() != initial_name_;
        const bool         keep_parent = keep_edits && parent_editable_ && parent_choice_->currentText() != initial_parent_;
        const double       old_axis[3]     = { initial_.axis.x, initial_.axis.y, initial_.axis.z };
        const double       old_offset[3]   = { initial_.offset.x, initial_.offset.y, initial_.offset.z };
        const double       old_rotation[3] = { initial_.rotation.x, initial_.rotation.y, initial_.rotation.z };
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

        initial_name_ = productText(link.name());
        if (!keep_name) {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->setText(initial_name_);
        }

        // The combo lists every link and lets the kit refuse the impossible ones (this link, a descendant): a second
        // "what may be a parent" rule in the panel would be the answer the kit already owns (`G1`).
        const QString chosen_parent = keep_parent ? parent_choice_->currentText() : QString();
        initial_parent_ =
          productText(joint != nullptr && joint->parentLink() != nullptr ? joint->parentLink()->name() : vn::String());
        parent_editable_ = editable && joint != nullptr;
        {
            const QSignalBlocker blocker(parent_choice_);
            parent_choice_->clear();
            for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : device.links()) {
                if (candidate != nullptr) {
                    parent_choice_->addItem(productText(candidate->name()));
                }
            }
            parent_choice_->setCurrentIndex(
              parent_choice_->findText(keep_parent && !chosen_parent.isEmpty() ? chosen_parent : initial_parent_));
        }
        parent_choice_->setEnabled(parent_editable_);
        apply_parent_->setEnabled(parent_editable_);

        joint_          = joint;
        initial_        = joint != nullptr ? robotstudio::kit::jointSpec(*joint) : robotstudio::kit::JointSpec{};
        limits_unit_    = unit;
        joint_editable_ = editable && joint != nullptr && dof <= 1;
        name_edit_->setEnabled(editable);
        rename_->setEnabled(editable);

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
    QLineEdit*   name_edit_{ nullptr };
    QPushButton* rename_{ nullptr };
    QComboBox*   parent_choice_{ nullptr };
    QPushButton* apply_parent_{ nullptr };
    QDoubleSpinBox* axis_[3]{};
    QDoubleSpinBox* lower_{ nullptr };
    QDoubleSpinBox* upper_{ nullptr };
    QDoubleSpinBox* position_[3]{};
    QDoubleSpinBox* rotation_[3]{};
    QPushButton*    apply_{ nullptr };

    QString                               initial_name_;
    QString                               initial_parent_;
    robotstudio::kit::JointSpec           initial_;
    /// The unit the limit fields are stated in; follows the joint's type.
    UnitSpec                              limits_unit_;
    const vn::robotics::workcell::Joint* joint_{ nullptr };
    bool                                  joint_editable_{ false };
    bool                                  parent_editable_{ false };
    /// Swallows the wheel over every numeric field: a scroll through the dock never edits a definition draft.
    WheelGuard                            guard_;
};

} // namespace robotstudio

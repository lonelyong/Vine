#pragma once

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

#include "ProductText.hpp"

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

        addTriple(grid, row, vn::appfw::translate(u8"robotstudio", u8"Axis"), axis_, QString(), -1.0e6, 1.0e6, 6);

        lower_ = new QDoubleSpinBox(this);
        upper_ = new QDoubleSpinBox(this);
        for (QDoubleSpinBox* box : { lower_, upper_ }) {
            box->setRange(-1.0e9, 1.0e9);
            box->setDecimals(6);
            box->setMinimumWidth(110);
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
     * @brief Fills the form from one link and the joint that carries it.
     *
     * @param link     The link the builder surfaces name.
     * @param joint    The joint that carries it; null for the base link.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     * @param device   The device the link belongs to: its links are the parent combo's choices.
     */
    void setLink(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint, bool editable,
                 const vn::robotics::workcell::Device& device)
    {
        initial_name_ = productText(link.name());
        {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->setText(initial_name_);
        }

        // The combo lists every link and lets the kit refuse the impossible ones (this link, a descendant): a second
        // "what may be a parent" rule in the panel would be the answer the kit already owns (`G1`).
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
            parent_choice_->setCurrentIndex(parent_choice_->findText(initial_parent_));
        }
        parent_choice_->setEnabled(parent_editable_);
        apply_parent_->setEnabled(parent_editable_);

        joint_          = joint;
        initial_        = joint != nullptr ? robotstudio::kit::jointSpec(*joint) : robotstudio::kit::JointSpec{};
        const std::size_t dof = joint != nullptr ? joint->dofInfos().size() : 0;
        joint_editable_ = editable && joint != nullptr && dof <= 1;
        revolute_       = dof == 1 && joint->dofInfos().front().type == vn::robotics::kinematics::DofType::RevoluteJoint;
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

        const QString suffix = revolute_ ? QStringLiteral(" °") : QStringLiteral(" mm");
        lower_->setSuffix(suffix);
        upper_->setSuffix(suffix);
        const double scale = revolute_ ? 180.0 / 3.14159265358979323846 : 1.0;

        axis_[0]->setValue(initial_.axis.x);
        axis_[1]->setValue(initial_.axis.y);
        axis_[2]->setValue(initial_.axis.z);
        lower_->setValue(initial_.lower * scale);
        upper_->setValue(initial_.upper * scale);
        position_[0]->setValue(initial_.offset.x);
        position_[1]->setValue(initial_.offset.y);
        position_[2]->setValue(initial_.offset.z);
        rotation_[0]->setValue(initial_.rotation.x);
        rotation_[1]->setValue(initial_.rotation.y);
        rotation_[2]->setValue(initial_.rotation.z);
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
        joint_          = nullptr;
        joint_editable_ = false;
        revolute_       = false;
        parent_editable_ = false;
        initial_parent_.clear();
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

    /// Whether the joint fields differ from the state the form was filled with.
    [[nodiscard]] bool jointChanged() const
    {
        if (!joint_editable_ || joint_ == nullptr) {
            return false;
        }
        // The tolerances are the precision the fields SHOW: the axis has six decimals, the limits six of their unit,
        // and the position/rotation three (millimetres / degrees). A field that was only rounded for display must not
        // turn an untouched Apply into a definition edit.
        const robotstudio::kit::JointSpec value = jointValue();
        const double                     scale = revolute_ ? 3.14159265358979323846 / 180.0 : 1.0;
        return !value.axis.isEqual(initial_.axis, 1.0e-6) || std::abs(value.lower - initial_.lower) > (1.0e-6 * scale) ||
               std::abs(value.upper - initial_.upper) > (1.0e-6 * scale) || !value.offset.isEqual(initial_.offset, 1.0e-3) ||
               !value.rotation.isEqual(initial_.rotation, 1.0e-3);
    }

    /// The joint the form currently edits, or null.
    [[nodiscard]] const vn::robotics::workcell::Joint* joint() const
    {
        return joint_;
    }

    /// The joint fields as a complete spec, with the limits converted back into the model's unit.
    [[nodiscard]] robotstudio::kit::JointSpec jointValue() const
    {
        robotstudio::kit::JointSpec spec = initial_;
        spec.axis                        = { axis_[0]->value(), axis_[1]->value(), axis_[2]->value() };
        if (joint_ != nullptr && !joint_->dofInfos().empty()) {
            const double scale = revolute_ ? 3.14159265358979323846 / 180.0 : 1.0;
            spec.lower         = lower_->value() * scale;
            spec.upper         = upper_->value() * scale;
        }
        spec.offset   = { position_[0]->value(), position_[1]->value(), position_[2]->value() };
        spec.rotation = { rotation_[0]->value(), rotation_[1]->value(), rotation_[2]->value() };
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
            fields->addWidget(boxes[index]);
        }
        addRow(grid, row, caption, fields);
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
    const vn::robotics::workcell::Joint* joint_{ nullptr };
    bool                                  joint_editable_{ false };
    bool                                  parent_editable_{ false };
    bool                                  revolute_{ false };
};

} // namespace robotstudio

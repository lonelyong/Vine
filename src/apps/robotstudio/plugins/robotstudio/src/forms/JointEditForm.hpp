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
    explicit JointEditForm(QWidget* parent = nullptr);

  public:
    /// Fired when the user commits the joint fields.
    std::function<void()> on_apply;

    /**
     * @brief Fills the form from the joint that carries the shown link, dropping what the fields held.
     *
     * @param joint    The joint to state; null for a link that hangs on none.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     */
    void setJoint(const vn::robotics::workcell::Joint* joint, bool editable);

    /**
     * @brief Brings the form to a new baseline without discarding what the user typed.
     *
     * @param joint    The joint to state; null for a link that hangs on none.
     * @param editable Whether this document IS the definition.
     */
    void rebase(const vn::robotics::workcell::Joint* joint, bool editable);

    /// Disables and clears the form: there is no joint to show.
    void clear();

    /**
     * @brief Puts the joint's limits into the fields without committing them (a case drives what a user types).
     *
     * @param lower The lower limit, in the joint's own display unit.
     * @param upper The upper limit, in the joint's own display unit.
     */
    void setLimits(double lower, double upper);

    /**
     * @brief Puts the joint's axis into the fields without committing it.
     *
     * @param x The axis' x component.
     * @param y The axis' y component.
     * @param z The axis' z component.
     */
    void setAxis(double x, double y, double z);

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
    [[nodiscard]] robotstudio::kit::JointSpec jointValue() const;

  private:
    /**
     * @brief Adds one caption and one field row.
     *
     * @param grid    The form's grid.
     * @param row     The grid row to fill; advanced by the call.
     * @param caption The translated caption.
     * @param fields  The row's fields.
     */
    static void addRow(QGridLayout& grid, int& row, const vn::String& caption, QLayout* fields);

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
                   const QString& suffix, double minimum, double maximum, int decimals);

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
    void applyBaseline(const vn::robotics::workcell::Joint* joint, bool editable, bool keep_edits);

    /// Whether the axis field group differs from the definition's.
    [[nodiscard]] bool axisChanged() const;

    /// Whether the lower limit field differs from the definition's.
    [[nodiscard]] bool lowerChanged() const;

    /// Whether the upper limit field differs from the definition's.
    [[nodiscard]] bool upperChanged() const;

    /// Whether a limit field differs from the definition's.
    [[nodiscard]] bool limitsChanged() const;

    /// Whether the placement field group differs from the definition's.
    [[nodiscard]] bool offsetChanged() const;

    /// Whether the rotation field group differs from the definition's.
    [[nodiscard]] bool rotationChanged() const;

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

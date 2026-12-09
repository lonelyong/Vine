#pragma once

#include <array>
#include <functional>

#include <QString>

#include <vine/math/Vector3.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "JointUnits.hpp"
#include "WheelGuard.hpp"

class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;

namespace robotstudio
{

class PlacementEdit;

/**
 * @brief The Joint page of the link information panel: the facts a carrier joint fixes, and the fields that edit it.
 *
 * @details
 * - TWO KINDS OF CONTROL, TWO RULES: a joint's KIND and the LINK it hangs from are stated at creation (`add_link`) and
 *   never edited here, so they are DISABLED choices the page states from the definition; its axis, limits, dynamic
 *   limits and pose are the page's fields, each committed as `set_joint` when it is finished (`2.34`, `C8`).
 * - IT OWNS NO DOCUMENT AND NO COMMAND: the page states widgets and answers what they say (`spec()`, `delta()`); the
 *   panel owns the document and dispatches `set_joint` with only the groups this value marks (`2.31`, `C8`).
 * - A DRAFT IS READ BEFORE THE BASELINE MOVES: `stateFields()` keeps every field the user changed, so an edit another
 *   surface commits never throws away what is being typed, and a changed unit drops a limit instead of re-reading it
 *   (`2.31`, `P14`).
 * - EVERY FIELD IS ENABLED FROM THE SUBJECT, NEVER FROM ITS OWN HISTORY: a joint with no degree of freedom states a
 *   pose only, a multi-degree-of-freedom joint states nothing (one axis/limit pair cannot describe it, `G4`), and a
 *   scene's device states nothing at all (`2.34`, `G4`).
 */
class LinkInfoJointPage {
  public:
    /// The widgets the page drives; `LinkInfoPanel.ui` owns the groups and captions, the page fills them.
    struct Widgets {
        /// The caption of the joint's kind.
        QLabel*         type_label{ nullptr };
        /// The joint's kind; disabled, because creation fixed it.
        QComboBox*      type{ nullptr };
        /// The caption of the link the joint hangs from.
        QLabel*         parent_link_label{ nullptr };
        /// The joint's parent link; disabled, because creation fixed it.
        QComboBox*      parent_link{ nullptr };
        /// The group the page's six pose numbers are placed in.
        QGroupBox*      pose_group{ nullptr };
        /// X component of the joint's axis, in the joint frame.
        QDoubleSpinBox* axis_x{ nullptr };
        /// Y component of the joint's axis.
        QDoubleSpinBox* axis_y{ nullptr };
        /// Z component of the joint's axis.
        QDoubleSpinBox* axis_z{ nullptr };
        /// Lower travel limit, in the joint's display unit.
        QDoubleSpinBox* lower{ nullptr };
        /// Upper travel limit, in the joint's display unit.
        QDoubleSpinBox* upper{ nullptr };
        /// Maximum velocity, in the joint's display unit per second.
        QDoubleSpinBox* velocity{ nullptr };
        /// Maximum acceleration, in the joint's display unit per second squared.
        QDoubleSpinBox* acceleration{ nullptr };
    };

    /// Which groups of the fields differ from the definition.
    struct Delta {
        /// The axis triple differs.
        bool axis{ false };
        /// The pose's offset differs.
        bool offset{ false };
        /// The pose's rotation differs.
        bool rotation{ false };
        /// The lower travel limit differs.
        bool lower{ false };
        /// The upper travel limit differs.
        bool upper{ false };
        /// The velocity limit differs.
        bool velocity{ false };
        /// The acceleration limit differs.
        bool acceleration{ false };

        /// Whether any group would be stated.
        [[nodiscard]] bool any() const noexcept
        {
            return axis || offset || rotation || lower || upper || velocity || acceleration;
        }
    };

    /**
     * @brief Builds the page over the widgets the .ui file created, and puts the six pose numbers in its group.
     *
     * @param widgets The page's widgets; borrowed, owned by the panel's widget tree.
     */
    explicit LinkInfoJointPage(const Widgets& widgets);

    /// Fired when the user commits one of the page's fields.
    std::function<void()> on_edited;

  public:
    /**
     * @brief States the two disabled choices from the joint and the device whose links its parent is chosen from.
     *
     * @details
     * - The kind combo offers the kinds creation makes (`fixed` / `revolute` / `prismatic`) and keeps any other kind a
     *   loaded package states, so the field never shows a value it would have to round to a neighbour.
     * - A link that hangs on no joint hides both choices: the page has no joint to state.
     *
     * @param device The device whose links the parent choice lists.
     * @param joint  The joint that carries the shown link; null for a link that hangs on none.
     */
    void stateChoices(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Joint* joint);

    /**
     * @brief States the axis, the limits and the pose from the joint, keeping the drafts this refresh allows.
     *
     * @param joint      The joint that carries the shown link; null disables every field.
     * @param editable   Whether this document IS the definition.
     * @param keep_edits true to leave every field the user changed alone.
     */
    void stateFields(const vn::robotics::workcell::Joint* joint, bool editable, bool keep_edits);

    /// Empties the page: there is no link, and so no joint, to show.
    void clear();

    /// The joint the fields state; null when there is none.
    [[nodiscard]] const vn::robotics::workcell::Joint* joint() const noexcept
    {
        return joint_;
    }

    /// Whether the fields may install an edit (a scene, a multi-degree-of-freedom joint and no joint state no).
    [[nodiscard]] bool isEditable() const noexcept
    {
        return editable_;
    }

    /// The fields as a complete spec, the limits converted back into the model's unit.
    [[nodiscard]] robotstudio::kit::JointSpec spec() const;

    /// Which groups the fields state that the definition does not.
    [[nodiscard]] Delta delta() const;

    /**
     * @brief The disabled choice one caption names.
     *
     * @param caption The English source caption (`"Type"`, `"Parent link"`).
     * @return The field, or null when no choice row carries that caption.
     */
    [[nodiscard]] const QComboBox* choice(const char* caption) const;

    /**
     * @brief The value one caption's choice states.
     *
     * @param caption The English source caption.
     * @return The entry's text; empty when no choice row carries that caption.
     */
    [[nodiscard]] QString choiceText(const char* caption) const;

    /**
     * @brief Whether one caption's choice is shown right now.
     *
     * @param caption The English source caption.
     * @return true when the choice row is shown.
     */
    [[nodiscard]] bool choiceVisible(const char* caption) const;

    /**
     * @brief Puts the travel limits into the fields without committing them.
     *
     * @param lower The lower limit, in the joint's own display unit.
     * @param upper The upper limit, in the joint's own display unit.
     */
    void putLimits(double lower, double upper);

    /**
     * @brief Puts the velocity limit into the field without committing it.
     *
     * @param value The velocity in the joint's own display unit per second.
     */
    void putVelocity(double value);

    /**
     * @brief Puts the acceleration limit into the field without committing it.
     *
     * @param value The acceleration in the joint's own display unit per second squared.
     */
    void putAcceleration(double value);

    /**
     * @brief Puts an axis into the fields without committing it.
     *
     * @param x The axis' x component.
     * @param y The axis' y component.
     * @param z The axis' z component.
     */
    void putAxis(double x, double y, double z);

  private:
    /// Which of the fields hold a draft: a value the user typed that the definition does not state.
    struct Draft {
        /// Per axis component.
        std::array<bool, 3> axis{};
        /// Per offset component.
        std::array<bool, 3> offset{};
        /// Per rotation component.
        std::array<bool, 3> rotation{};
        bool                lower{ false };
        bool                upper{ false };
        bool                velocity{ false };
        bool                acceleration{ false };
    };

    /// Reads which fields hold a draft against the baseline they were filled from, in the unit they will be stated in.
    [[nodiscard]] Draft draft(const UnitSpec& units) const;

    /// Enables the fields the subject allows and states their unit, precision and suffixes.
    void stateEnablement();

    /// Writes the definition's values into the fields, except where a draft lives.
    void restate(const Draft& draft);

    /// Hides and empties the two disabled choices.
    void clearChoices();

    /**
     * @brief The n-th field of the axis triple, in x/y/z order.
     *
     * @param index 0, 1 or 2.
     * @return The field; the three are fixed by the .ui file, so any valid index names one.
     */
    [[nodiscard]] QDoubleSpinBox* axisAt(int index) const;

    /// The axis the three fields state.
    [[nodiscard]] vn::math::Vec3d typedAxis() const;

  private:
    /// The widgets the panel handed over; borrowed, owned by the panel's widget tree.
    Widgets                       widgets_;
    /// The six numbers that place the joint; the group's layout owns it.
    PlacementEdit*                pose_edit_{ nullptr };
    /// Swallows the wheel over the page's numbers: a scroll through the dock never edits a definition.
    WheelGuard                    guard_;

    /// The joint the fields state, its values when the fields were filled, and the unit they are stated in.
    const vn::robotics::workcell::Joint* joint_{ nullptr };
    robotstudio::kit::JointSpec          initial_{};
    UnitSpec                             unit_{};
    /// Whether the fields may install an edit.
    bool                                 editable_{ false };
};

} // namespace robotstudio

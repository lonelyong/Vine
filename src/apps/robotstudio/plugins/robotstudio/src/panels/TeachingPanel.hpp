#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include <QComboBox>
#include <QFrame>
#include <QLabel>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/robotics/kinematics/Q.hpp>

#include "JointSlider.hpp"
#include "PanelBase.hpp"
#include "ReferenceFrames.hpp"

QT_BEGIN_NAMESPACE
namespace Ui
{
class TeachingPanel;
}
QT_END_NAMESPACE

class QSlider;

namespace vn::robotics::kinematics
{
struct DofInfo;
class State;
class Frame;
} // namespace vn::robotics::kinematics

namespace vn::robotics::workcell
{
class Joint;
class MotionDevice;
} // namespace vn::robotics::workcell

namespace robotstudio
{

class JointSlider;

/**
 * @brief `robotstudio.dock.teaching`: the scene's teaching surface, joint rows or end-effector pose rows per device.
 *
 * @details
 * - A SCENE IS THE ONLY DOCUMENT THIS PANEL TEACHES: a scene's package stores joint values (2.7), so a row writes
 *   content the document can save; an `.rsdev` stores a definition and no joint values, so building a device never jogs
 *   it. A device document states that reason instead of showing rows, because a dock the user opens always says what it
 *   is for (`G4`).
 * - TWO MODES, ONE WRITE: joint teaching moves one row per degree of freedom; end-effector teaching moves six pose rows
 *   (X, Y, Z, RX, RY, RZ) in a reference frame, solves the device's inverse kinematics, and applies the solution
 *   nearest the current state. Both modes write through `RoboticsDocument::applyJointValues`, which is where "the joint
 *   values a scene stores are its content" is decided (2.11). The panel never touches the document's flag, signal or
 *   save policy.
 * - EVERY DEVICE IS SHOWN, IN BOTH MODES: a group per motion device (a device whose joints are all fixed has none) with
 *   a device picker rejected (`D13`), so a workcell's several devices stay visible and their rows scroll; the
 *   end-effector mode adds one pose group per device rather than hiding the others behind a combo (`3.8`, `G8`). Each
 *   group opens with its device's name and, once there is more than one, the rule that separates it from the next.
 * - ONE ROW PER DEGREE OF FREEDOM, BOUND BY THAT JOINT'S OWN FACTS: `buildJointRows()` reads `joint->dofInfos()` - the
 *   joint it is already walking - so a row's range is the one the definition states and `isBounded()` is the one rule
 *   for the model's "(0, 0) means unbounded". A row is captioned by its ORDINAL inside the device (`DoF 1`, `DoF 2`,
 *   ...), so the rows read as a sequence whatever the definition names its joints, and every device starts at one.
 *   Nothing maps this panel's Q order onto a second list of bounds (`2.28`, `2.31`).
 * - THE CONTROLS ARE A BLOCK, AND THE VALUE IS A COLUMN: the mode and reference-frame pickers are closed by a rule, so
 *   they do not read as the first two rows of a device. Every row on screen states its value in ONE column width - the
 *   widest value the rows need - because a field sized by its own unit would put a pose group's millimetres beside its
 *   degrees at two different widths and break the line the eye follows (`G11`).
 * - A GESTURE IS THE ROW'S (`JointSlider`): a drag POSES LIVE - every move previews the picture, and the release is
 *   the gesture's one content write - an entry writes when its field is finished, a step button once per click, and a
 *   keyboard burst once per burst. This panel only says which device a row belongs to and what a write means
 *   (`2.30`): a preview and a commit are one call with one argument, because the document's format decides what each
 *   of them changes.
 * - RE-SYNCING IS NOT A REBUILD: the scene's own write announces `changed` from inside a row's commit, so a refresh
 *   that finds the same devices in the same mode only moves the rows to the state's values. Replacing the emitting
 *   widget there is the trap this rule keeps out (`C17`, `P8`).
 * - THE ARRANGEMENT IS A FILE, THE ROWS ARE NOT: `TeachingPanel.ui` holds what every scene shows the same way - the
 *   mode and reference pickers, the rule that closes them, the sentence and the two home verbs - while a row exists
 *   only because a device states a degree of freedom, so the rows are built in code (`2.34`). The words are the
 *   class's, because `lupdate` extracts a `.ui` literal under the form's own context.
 * - NO MOTION DEVICE AND NO MOVABLE JOINT ARE TWO SENTENCES: a scene without a device and a scene whose devices state
 *   only fixed joints are different facts, and a user looking at a robot that will not move needs the second one
 *   (`G4`).
 */
class TeachingPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel from `TeachingPanel.ui`; nothing is shown until `follow()` names a document.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit TeachingPanel(QWidget* parent = nullptr);

    /// Releases the widget tree the .ui file builds.
    ~TeachingPanel() override;

  public:
    /// Motion devices this panel shows rows for (a device whose joints are all fixed has none).
    int deviceCount() const
    {
        return static_cast<int>(groups_.size());
    }

    /// Rows across all devices: one per degree of freedom, or six pose rows per device in end-effector mode.
    int sliderCount() const
    {
        return static_cast<int>(rows_shown_.size());
    }

    /// The sentence shown instead of the rows; empty while the panel shows rows.
    QString messageText() const;

    /// The name of one device's group label.
    QString deviceLabel(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].label->text()
                                                                       : QString();
    }

    /// The sentence a device group states when it cannot pose (no IK solver, no end frame); empty when it can.
    QString deviceNote(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].noteText
                                                                       : QString();
    }

    /// Whether one device's header carries the rule that separates it from the next; false for the only device.
    bool deviceSeparated(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size())
                 ? groups_[static_cast<std::size_t>(device)].rule != nullptr
                 : false;
    }

    /// The caption of one row's joint or pose component.
    QString jointLabel(int slider) const
    {
        const RowInfo* info = rowInfo(slider);
        return info != nullptr ? info->row->caption() : QString();
    }

    /// The joint value or pose component a row currently stands for, in the model's unit.
    double sliderValue(int slider) const
    {
        const RowInfo* info = rowInfo(slider);
        return info != nullptr ? info->row->value() : 0.0;
    }

    /// What a row's number field reads, unit included (`"45.000 °"`, `"123.456 mm"`).
    QString sliderText(int slider) const
    {
        const RowInfo* info = rowInfo(slider);
        return info != nullptr ? info->row->valueText() : QString();
    }

    /// The width one row's value field occupies; every row of a build shares it, so the column lines up.
    int sliderValueWidth(int slider) const
    {
        const RowInfo* info = rowInfo(slider);
        return info != nullptr ? info->row->valueWidth() : 0;
    }

    /// Whether the mode and reference-frame controls are closed by the rule above the rows.
    bool controlsSeparated() const;

    /**
     * @brief One row's slider handle: what a case sends the events a hand and a wheel would.
     *
     * @param slider The row index.
     * @return The slider, or null for an index a rebuild has already dropped; borrowed.
     */
    QSlider* sliderWidget(int slider) const
    {
        const RowInfo* info = rowInfo(slider);
        return info != nullptr ? info->row->sliderHandle() : nullptr;
    }

    /**
     * @brief Moves a row the way a user would, and applies it.
     *
     * @param slider The row index.
     * @param value  The joint value or pose component to stand for, in the model's unit; clamped to the row's range.
     */
    void setJointValue(int slider, double value);

    /// Whether the panel is in end-effector teaching mode.
    [[nodiscard]] bool isEndEffectorMode() const
    {
        return mode_ == Mode::EndEffector;
    }

    /**
     * @brief Switches the mode, as the mode picker does.
     *
     * @param end true for end-effector teaching, false for joint teaching.
     */
    void setEndEffectorMode(bool end);

    /**
     * @brief Writes a whole model pose into one device's six rows, then solves and applies it once.
     *
     * @details
     * - This is the end-effector mode's test seam and the shape a pasted pose will use: the six rows are written
     *   silently, then one IK step runs, so a case does not drive six half-poses.
     * - The values are in the model's unit: millimetres and radians, in the reference frame the rows state.
     *
     * @param device Index into `groups_`; ignored when it is not a device group.
     * @param pose   X, Y, Z, RX, RY, RZ in the model's unit.
     */
    void setEndPose(int device, const std::array<double, 6>& pose);

    /// The number of inverse-kinematics solutions the last solve found for one device; zero when none was solved.
    int endSolutionCount(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size())
                 ? static_cast<int>(groups_[static_cast<std::size_t>(device)].solutions_q.size())
                 : 0;
    }

    /**
     * @brief Applies one of a device's listed IK solutions, as picking it in the group's combo does.
     *
     * @param device   Index into `groups_`.
     * @param solution Index into the group's solution list.
     */
    void selectEndSolution(int device, int solution);

    /// The reference frame the end-effector rows are stated in.
    QString referenceFrameText() const;

    /// The reference frames the scene offers (the world frame first).
    int referenceFrameCount() const
    {
        return static_cast<int>(reference_frames_.size());
    }

    /// Selects one reference frame by index, as the picker does.
    void setReferenceFrameIndex(int index);

    /**
     * @brief Stores the selected motion device's current joint values as its home configuration.
     *
     * @details
     * - The edit is the `set_home` command's: a panel never mutates the definition (`C8`), and a scene package stores
     *   the home it writes (2.7).
     * - The subject is the picture's selection; with no motion device selected the panel says why instead of guessing.
     */
    void setAsHome();

    /**
     * @brief Moves the selected motion device to its home configuration.
     *
     * @details
     * - The move is a pose write, so it goes through the same `applyJointValues` a row uses and dirties a scene exactly
     *   as a row does.
     */
    void goHome();

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    enum class Mode
    {
        Joint = 0,
        EndEffector = 1,
    };

    /// One device's caption, the sentence it states when it cannot pose, and the IK solutions of its last solve.
    struct Group {
        /// The group's caption.
        QLabel* label{ nullptr };
        /// The rule that separates this group's header from the next; null when the panel shows a single device.
        QFrame* rule{ nullptr };
        /// The sentence shown instead of usable rows; hidden when the group can pose.
        QLabel* note{ nullptr };
        /// The text `note` states; empty when the group can pose.
        QString noteText;
        /// The row holding the solutions combo; hidden until a solve produces solutions.
        QWidget* solution_row{ nullptr };
        /// The solutions combo; null in joint mode or when the device cannot solve.
        QComboBox* solutions{ nullptr };
        /// The device its rows were built for.
        const vn::robotics::workcell::MotionDevice* device{ nullptr };
        /// The solutions the last solve produced, in the combo's order.
        std::vector<vn::robotics::kinematics::Q> solutions_q;
    };

    /// One row: a joint's degree of freedom or one pose component.
    struct RowInfo {
        /// Index into `groups_`.
        int device{ 0 };
        /// The Q offset (joint mode) or the pose component 0..5 (end-effector mode).
        std::size_t index{ 0 };
        /// The row widget; it states its own caption.
        JointSlider* row{ nullptr };
    };

    /// The range a row accepts, in the model's unit.
    struct Bounds {
        double lower{ 0.0 };
        double upper{ 1.0 };
    };

    /**
     * @brief The motion devices of one scene, in the order the document lists them.
     *
     * @param source The document's scene.
     * @return Every motion device; borrowed.
     */
    static std::vector<const vn::robotics::workcell::MotionDevice*> motionDevicesOf(const SceneSource& source);

    /**
     * @brief The devices of that list that state at least one degree of freedom.
     *
     * @param devices Every motion device of the scene.
     * @return The ones a row can stand for; borrowed.
     */
    static std::vector<const vn::robotics::workcell::MotionDevice*>
    movableDevicesOf(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices);

    /**
     * @brief The range one degree of freedom is taught over.
     *
     * @details
     * - A bounded joint answers its own `[lower, upper]`. The model's (0, 0) pair (`isBounded()` is false) means
     *   unbounded, which a slider cannot express as a range, so the row uses the range the TYPE is taught in and writes
     *   the value back to a model that accepts any value there.
     *
     * @param dof The degree of freedom.
     * @return The row's range, in the model's unit.
     */
    [[nodiscard]] static Bounds teachingRange(const vn::robotics::kinematics::DofInfo& dof);

    /**
     * @brief Whether the rows on screen are exactly the ones a refresh found.
     *
     * @details
     * - A scene's edits replace neither its objects nor a device's joints (2.19), so the identity of the devices plus
     *   the mode is the whole answer: the same devices in the same mode mean the rows may stay, whatever their values
     *   became.
     *
     * @param devices The devices a rebuild would show.
     * @return true when the rows already show them.
     */
    [[nodiscard]] bool showsDevices(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices) const;

    /// Drops every row; the widgets go once the event loop gets a turn, so a handler that started this cannot die here.
    void clearRows();

    /**
     * @brief Creates one group per movable device and the mode's rows.
     *
     * @param devices The devices to show.
     */
    void buildRows(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices);

    /**
     * @brief Creates one joint row per degree of freedom of a device.
     *
     * @param device Index into `groups_`.
     * @param motion The device.
     */
    void buildJointRows(int device, const vn::robotics::workcell::MotionDevice& motion);

    /**
     * @brief Creates the six pose rows (and the solutions row) of a device.
     *
     * @param device Index into `groups_`.
     * @param motion The device.
     */
    void buildEndRows(int device, const vn::robotics::workcell::MotionDevice& motion);

    /**
     * @brief Creates one row and states it.
     *
     * @details
     * - ONE SHAPE FOR BOTH MODES: a joint's degree of freedom and a pose component are the same row - a caption, a
     *   unit, a range and one gesture - so the two builders state what differs and this function states the rest (`G1`).
     *
     * @param device  Index into `groups_`.
     * @param index   The Q offset (joint mode) or the pose component 0..5 (end-effector mode).
     * @param caption The row's caption.
     * @param units   The unit and precision its numbers are stated in.
     * @param bounds  The range it accepts, in the model's unit.
     * @return The row; the layout owns it.
     */
    JointSlider* addRow(int device, std::size_t index, const QString& caption, const UnitSpec& units, Bounds bounds);

    /**
     * @brief Writes one device's whole configuration from its rows.
     *
     * @details
     * - ONE WRITE, TWO GESTURE HALVES: a drag's move and its release state the same values, and only the `JointWrite`
     *   says which half this is - the document's format decides what each changes (`2.30`, `2.11`).
     *
     * @param device Index into `groups_`.
     * @param write  Whether the hand is still moving (`Preview`) or the gesture ended (`Commit`).
     */
    void writeRows(int device, JointWrite write);

    /**
     * @brief Turns one device's six pose rows into a target pose, solves IK, and applies the solution nearest the
     *        current state.
     *
     * @param device Index into `groups_`.
     */
    void commitEnd(int device);

    /**
     * @brief Writes a device's configuration through the document, and never leaves a refusal silent.
     *
     * @param device The device the values belong to.
     * @param q      The joint values.
     * @param write  Whether the hand is still moving (`Preview`) or the gesture ended (`Commit`).
     */
    void applyQ(const vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q,
                JointWrite write);

    /**
     * @brief Moves every row to the state's values; a refresh with the same devices and mode.
     *
     * @param state The state posing the scene.
     */
    void syncValues(const vn::robotics::kinematics::State& state);

    /**
     * @brief Moves one device's six pose rows to the state's pose, relative to the current reference frame.
     *
     * @param device Index into `groups_`.
     * @param state  The state posing the scene.
     */
    void syncEndRows(int device, const vn::robotics::kinematics::State& state);

    /**
     * @brief Lists one device's solutions in its combo, with the nearest one selected.
     *
     * @param device    Index into `groups_`.
     * @param solutions The solutions the solve produced.
     */
    void fillSolutions(int device, const std::vector<vn::robotics::kinematics::Q>& solutions);

    /// Repopulates the reference-frame picker, keeping the selected frame when it still exists.
    void rebuildReferenceFrames(const SceneSource& source);

    /// Writes the shell's fixed words; the `.ui` file holds the arrangement and no text, and the row words belong to
    /// their builders (`2.34`).
    void buildVocabulary();

    /**
     * @brief Why the panel shows no row, or nothing when it does.
     *
     * @details
     * - THE SENTENCE IS A FUNCTION OF THE SUBJECT: four facts leave the panel without rows - no document, a device
     *   definition, a scene without a motion device, a scene whose devices are all fixed - and each states its own
     *   reason, so a new one cannot be added without naming why it is not the previous one (`G4`).
     *
     * @param document The current document; null when none is open.
     * @param is_scene Whether the document is a scene (the only kind that stores joint values, `2.7`).
     * @param devices  Every motion device the scene holds.
     * @param movable  Those that state at least one degree of freedom.
     * @return The sentence to show, or an empty string when the rows speak for themselves.
     */
    [[nodiscard]] static vn::String noRowsReason(const RoboticsDocument* document, bool is_scene,
                                                 const std::vector<const vn::robotics::workcell::MotionDevice*>& devices,
                                                 const std::vector<const vn::robotics::workcell::MotionDevice*>& movable);

    /// Shows the mode, reference-frame and home controls only for a scene, and the reference picker in its own mode.
    void updateSceneControls(bool is_scene);

    /// Enables the home verbs only for a selected motion device of this scene.
    void updateHomeButtons();

    /// The selected motion device of this document's scene, or null when the picture selects none.
    [[nodiscard]] const vn::robotics::workcell::MotionDevice* selectedMotionDevice();

    /// The frame the end-effector rows are stated in, or null when the picker has none.
    [[nodiscard]] const vn::robotics::kinematics::Frame* currentReferenceFrame() const;

    /**
     * @brief The device one group shows.
     *
     * @param device Index into `groups_`.
     * @return The device, or null for an index a rebuild has already dropped.
     */
    [[nodiscard]] const vn::robotics::workcell::MotionDevice* groupDevice(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].device
                                                                       : nullptr;
    }

    /**
     * @brief One row, or null for an index a rebuild has already dropped.
     *
     * @param slider The row index.
     * @return The row; borrowed.
     */
    [[nodiscard]] const RowInfo* rowInfo(int slider) const
    {
        return slider >= 0 && slider < static_cast<int>(rows_shown_.size())
                 ? &rows_shown_[static_cast<std::size_t>(slider)]
                 : nullptr;
    }

    /**
     * @brief One row, mutable.
     *
     * @param slider The row index.
     * @return The row, or null for an index a rebuild has already dropped.
     */
    [[nodiscard]] RowInfo* rowInfoMutable(int slider)
    {
        return slider >= 0 && slider < static_cast<int>(rows_shown_.size())
                 ? &rows_shown_[static_cast<std::size_t>(slider)]
                 : nullptr;
    }

  private:
    /// The mode one picker entry states.
    [[nodiscard]] static Mode modeAt(int index);

    /// The picker entry one mode occupies.
    [[nodiscard]] static int modeIndex(Mode mode);

    /// Switches the rows between joint and end-effector teaching.
    void modeChanged(int index);

    /// Re-states the pose rows in the newly chosen reference frame.
    void referenceFrameChanged();

  private:
    /// The widget tree `TeachingPanel.ui` describes: the arrangement is the file's, the words are this class's.
    Ui::TeachingPanel* const ui_;

    std::vector<Group>   groups_;
    std::vector<RowInfo> rows_shown_;
    /// The frames the reference picker lists, in its order; borrowed from the scene.
    std::vector<ReferenceFrame> reference_frames_;

    /// The mode the user picked; the rows follow it on the next rebuild.
    Mode mode_{ Mode::Joint };
    /// The mode the rows on screen were built for; a mismatch is what a mode switch changes.
    Mode rows_mode_{ Mode::Joint };
};

} // namespace robotstudio

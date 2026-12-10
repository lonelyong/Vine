#pragma once

#include <cstddef>
#include <vector>

#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "PanelBase.hpp"
#include "ReferenceFrames.hpp"

class QComboBox;
class QLabel;
class QPushButton;

namespace robotstudio
{

class PlacementEdit;

/**
 * @brief `robotstudio.dock.pose`: the selected scene object's pose in a chosen reference frame.
 *
 * @details
 * - THE CELL'S OBJECTS HAD NO MOVER: a scene can add a device, a part and a coordinate and rename, mount and remove
 *   them, but nothing stated WHERE one sits except its mount's parent - so a part could not be put beside a table and
 *   a coordinate could not be placed at all. This panel is that surface, the numeric counterpart of the reference
 *   tool's object pose panel (`2.44`, `F32`).
 * - SIX NUMBERS IN A CHOSEN FRAME: the fields are `PlacementEdit` (millimetres and extrinsic-XYZ degrees), the combo
 *   lists the frames the scene offers (`referenceFrames()`), and every commit states the pose in that frame - the kit
 *   composes it into the object's parent frame, so a reference that moves (another object) is one pick away (`G4`).
 * - A LIVE FIELD WRITES THE DOCUMENT VERB: each finished field calls `RoboticsDocument::setObjectPose()`, which is the
 *   scene's one content edit for a pose (`C8`, `2.17`); the panel never mutates the workcell itself.
 * - OK AND RESET ARE ONE BASELINE: selecting an object records its pose in the world frame, Ok records the current pose
 *   as the new baseline, and Reset writes the baseline back - a scratch gesture for "put it back", never a second copy
 *   of the document's truth (`G1`).
 * - A REFRESH RESTATES, NEVER REPLACES: a selection or content change re-reads the pose and rewrites the numbers while
 *   the widgets stay, so the panel may run inside the spin box's own commit (`C17`, `P8`).
 * - A DEVICE DEFINITION HAS NO SCENE OBJECT: the panel states that reason instead of showing fields that could not
 *   write anything (`G4`).
 */
class SceneObjectPosePanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel; nothing is shown until `follow()` names a document.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit SceneObjectPosePanel(QWidget* parent = nullptr);

  public:
    /// The subject label: the selected object's name, or the sentence that says why there is none.
    [[nodiscard]] QString subjectText() const;

    /// How many reference frames the picker lists.
    [[nodiscard]] int referenceFrameCount() const;

    /**
     * @brief One picker entry's label.
     *
     * @param index The entry's index.
     * @return The label, or an empty string outside the list.
     */
    [[nodiscard]] QString referenceFrameText(int index) const;

    /**
     * @brief Picks one reference frame.
     *
     * @details
     * - The numbers restate in the newly chosen frame and nothing is written: the frame is a display choice, not an
     *   edit (`2.44`).
     *
     * @param index The entry's index; an index outside the list is ignored.
     */
    void setReferenceFrameIndex(int index);

    /// The translation the six fields state, millimetres.
    [[nodiscard]] vn::math::Vec3d placementOffset() const;

    /// The rotation the six fields state, degrees.
    [[nodiscard]] vn::math::Vec3d placementRotation() const;

    /// Whether the fields accept an edit right now (a scene object is selected).
    [[nodiscard]] bool placementEditable() const
    {
        return editable_;
    }

    /**
     * @brief Types a placement and commits it, exactly as a finished field does.
     *
     * @param offset_mm    The translation to state, millimetres.
     * @param rotation_deg The rotation to state, degrees, extrinsic XYZ.
     */
    void setPlacement(const vn::math::Vec3d& offset_mm, const vn::math::Vec3d& rotation_deg);

    /// Accepts the current pose as the baseline (the Ok button).
    void acceptPlacement();

    /// Writes the baseline back (the Reset button).
    void resetPlacement();

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// Re-reads the current subject, the frame list and the numbers from the document and the view.
    void show();

    /// Fills the picker with the scene's reference frames, keeping the frame it showed when it is still there.
    void rebuildReferences();

    /// Writes the fields' numbers to the document as the pose in the chosen frame.
    void commitFields();

    /// Rewrites the six fields from the document, silently.
    void restateFields();

    /// Lets the fields edit, or makes them a read-only statement.
    void setEditable(bool editable);

    /// The frame the picker states; null when there is none.
    [[nodiscard]] vn::raw_ptr<const vn::robotics::kinematics::Frame> currentReference() const;

  private:
    QLabel*        subject_;
    QComboBox*     reference_;
    PlacementEdit* placement_;
    QPushButton*   accept_;
    QPushButton*   reset_;

    /// The frames the picker lists, in its order; borrowed from the shown scene.
    std::vector<ReferenceFrame> reference_frames_;
    /// The object this panel states; identity is the workcell's own pointer (`2.9`).
    vn::raw_ptr<const vn::robotics::workcell::SceneObject> shown_object_;
    /// The pose Reset writes back, in the workcell's world frame; captured on a new subject or by Ok.
    kit::ObjectPose baseline_;
    /// Whether the fields and both verbs accept an edit.
    bool editable_{ false };
};

} // namespace robotstudio

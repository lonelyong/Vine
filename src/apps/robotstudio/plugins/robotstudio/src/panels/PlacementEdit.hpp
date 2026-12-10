#pragma once

#include <functional>

#include <QWidget>

#include <vine/math/Vector3.hpp>

#include "WheelGuard.hpp"

QT_BEGIN_NAMESPACE
namespace Ui
{
class PlacementEdit;
}
QT_END_NAMESPACE

namespace robotstudio
{

/**
 * @brief Six numbers that place one frame in another: a translation in millimetres and an extrinsic-XYZ rotation in
 * degrees.
 *
 * @details
 * - ONE INPUT, THREE SUBJECTS: the pose of a joint and the placement of a visual and of a collision body are the same
 *   six numbers with the same meaning, the same range and the same precision (`kit::JointSpec` and
 *   `kit::GeometryPlacement` state both), so the boxes are one widget instead of three copies whose precision would
 *   drift apart (`G1`, `G6`).
 * - IT KNOWS NO MODEL AND NO COMMAND: it holds the values a user types and answers them. A joint's pose is committed as
 *   `set_joint` and a geometry's placement travels inside `add_visual` / `add_collision`, and neither rule lives here
 *   (`G1`, `G7`).
 * - A FIELD EDITS ONLY WHEN IT WAS THE TARGET: `on_edited` fires when a field is committed (Enter, or the focus
 *   leaves), never per keystroke, so one typed value is one edit. The wheel guard keeps a scroll through the dock from
 *   changing a number it passes over (`G11`).
 */
class PlacementEdit final : public QWidget {
  public:
    /**
     * @brief Builds the six fields from `PlacementEdit.ui`; they are read-only until `setEditable()`.
     *
     * @param parent Passed to the widget; the layout that takes it owns it.
     */
    explicit PlacementEdit(QWidget* parent = nullptr);

    /// Releases the widget tree the .ui file builds.
    ~PlacementEdit() override;

  public:
    /// Fired when the user commits one of the six fields.
    std::function<void()> on_edited;

    /**
     * @brief Puts a translation into the three offset fields.
     *
     * @param x Offset x component, millimetres.
     * @param y Offset y component, millimetres.
     * @param z Offset z component, millimetres.
     */
    void setOffset(double x, double y, double z);

    /**
     * @brief Puts an orientation into the three rotation fields.
     *
     * @param x Rotation about X, degrees.
     * @param y Rotation about Y, degrees.
     * @param z Rotation about Z, degrees.
     */
    void setRotation(double x, double y, double z);

    /// The translation the offset fields state, millimetres.
    [[nodiscard]] vn::math::Vec3d offset() const;

    /// The extrinsic-XYZ rotation the rotation fields state, degrees.
    [[nodiscard]] vn::math::Vec3d rotation() const;

    /**
     * @brief Lets the user edit the six fields, or makes them a read-only statement.
     *
     * @details
     * - A READ-ONLY `PlacementEdit` IS A STATEMENT: a surface that shows a placement it cannot write (a scene
     *   instance's geometry) still states the numbers, and only the edit is refused (`G4`).
     *
     * @param editable true when the subject accepts an edit; false makes the fields state values without writing.
     */
    void setEditable(bool editable);

  private:
    /// The widget tree `PlacementEdit.ui` describes: the arrangement is the file's, the words are this class's.
    Ui::PlacementEdit* const ui_;
    /// Swallows the wheel over the six fields: a scroll through the dock never edits a value.
    WheelGuard              guard_;
};

} // namespace robotstudio

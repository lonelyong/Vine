#pragma once

#include <functional>

#include <QComboBox>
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
#include <robotstudio/kit/DeviceEdit.hpp>

#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

/**
 * @brief The creation half of a link's collision bodies: one primitive and where it sits.
 *
 * @details
 * - IT STATES A NEW BODY, NOT AN EXISTING ONE: the fields answer a `CollisionSpec` the panel dispatches as
 *   `add_collision`; a body already in the definition is stated by the table above and removed by its row (`G3`,
 *   `C8`). Editing an existing body's size or pose is the backlog's, not a second use of this form (`G8`, `RS1`).
 * - THE PRIMITIVE DECIDES WHICH FIELDS MEAN WHAT: a box reads width / height / depth, a cylinder radius / height, a
 *   sphere a radius. The form disables the fields its primitive does not use and names the ones it does, instead of
 *   leaving three anonymous numbers a user has to guess the meaning of (`G4`).
 * - THE PLACEMENT IS THE JOINT FORM'S CONVENTION: offset in millimetres and an extrinsic-XYZ rotation in degrees, both
 *   in the link's base frame, so a body and a joint are placed with the same vocabulary (`2.29`, `2.33`).
 */
class CollisionEditForm final : public QWidget {
  public:
    /**
     * @brief Builds the fields; a device document may edit them, a scene shows them disabled.
     *
     * @param parent Passed to the widget; a dock re-parents it when it takes the panel over.
     */
    explicit CollisionEditForm(QWidget* parent = nullptr);

  public:
    /// Fired when the user commits the body.
    std::function<void()> on_add;

    /**
     * @brief Enables or disables the whole form.
     *
     * @param editable Whether the shown document IS the definition.
     */
    void setEditable(bool editable);

    /// Whether the shown document may install the body.
    [[nodiscard]] bool editable() const
    {
        return editable_;
    }

    /// The body the fields currently state.
    [[nodiscard]] robotstudio::kit::CollisionSpec spec() const;

    /// The chosen primitive.
    [[nodiscard]] robotstudio::kit::CollisionShape shape() const;

    /**
     * @brief Chooses one primitive (a case drives what the combo does).
     *
     * @param shape The primitive to state.
     */
    void setShape(robotstudio::kit::CollisionShape shape);

    /**
     * @brief Puts the shape's dimensions into the fields without committing them.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder); ignored by a sphere.
     * @param z Depth (a box); ignored by the round primitives.
     */
    void setSize(double x, double y, double z);

    /**
     * @brief Puts the body's offset into the fields without committing it.
     *
     * @param x Offset x component, millimetres.
     * @param y Offset y component, millimetres.
     * @param z Offset z component, millimetres.
     */
    void setOffset(double x, double y, double z);

    /**
     * @brief Puts the body's rotation into the fields without committing it.
     *
     * @param x Rotation about X, degrees.
     * @param y Rotation about Y, degrees.
     * @param z Rotation about Z, degrees.
     */
    void setRotation(double x, double y, double z);

    /// The Add button's action: fires `on_add` when the form may install a body.
    ///
    /// @return true when the callback was fired.
    bool add();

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
     * @param grid    The form's grid.
     * @param row     The grid row to fill; advanced by the call.
     * @param caption The translated caption.
     * @param boxes   Receives the three fields.
     * @param suffix  The unit appended to every field.
     */
    void addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
                   const QString& suffix);

    /// States which size fields the chosen primitive reads, what each one is, and the sentence that says so.
    void updateShapeFields();

  private:
    QComboBox*      shape_{ nullptr };
    QDoubleSpinBox* size_[3]{};
    QDoubleSpinBox* offset_[3]{};
    QDoubleSpinBox* rotation_[3]{};
    QLabel*         hint_{ nullptr };
    QPushButton*    add_{ nullptr };
    bool            editable_{ false };
    /// Swallows the wheel over every numeric field: a scroll through the dock never edits a definition draft.
    WheelGuard      guard_;
};

} // namespace robotstudio

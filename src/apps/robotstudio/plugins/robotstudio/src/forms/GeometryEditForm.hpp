#pragma once

#include <functional>
#include <map>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/Type.hpp>
#include <vine/appfw/Translation.hpp>
#include <robotstudio/kit/GeometryEdit.hpp>

#include "ProductText.hpp"
#include "WheelGuard.hpp"

namespace robotstudio
{

/**
 * @brief The creation half of a rigid body's geometry: one shape and where it sits.
 *
 * @details
 * - IT STATES A NEW GEOMETRY, NOT AN EXISTING ONE: the fields answer a `GeometrySource` and a `GeometryPlacement` the
 *   panel dispatches as `add_collision` or `add_visual`; a geometry already in the body is stated by the table above and
 *   removed by its row (`G3`, `C8`). Editing an existing geometry is the backlog's (`RS1`).
 * - THE ROW DECIDES WHICH FIELDS MEAN WHAT: the source combo is `kit::geometryTypes()`, so a primitive enables only the
 *   dimensions it reads and a file row shows the path field; the form never carries a second list of kinds (`G1`, `G9`).
 * - IT READS NO FILE AND OWNS NO MODEL: the command builds the shape (on a worker for a file) and the kit refuses what
 *   it cannot make; the form only states the request (`G1`, `G10`).
 * - THE PLACEMENT IS THE JOINT FORM'S CONVENTION: offset in millimetres and an extrinsic-XYZ rotation in degrees, both
 *   in the body's base frame, so a geometry and a joint are placed with the same vocabulary (`2.29`, `2.33`).
 * - SWITCHING SOURCES KEEPS WHAT WAS TYPED: the sizes and the path live only in this draft, so each row's values are
 *   remembered while the form is open and restored when the user switches back (`G3`).
 */
class GeometryEditForm final : public QWidget {
  public:
    /**
     * @brief Builds the fields; a device document may edit them, a scene shows them disabled.
     *
     * @param parent Passed to the widget; a dock re-parents it when it takes the panel over.
     */
    explicit GeometryEditForm(QWidget* parent = nullptr);

  public:
    /// Fired when the user commits the geometry.
    std::function<void()> on_add;

    /**
     * @brief Enables or disables the whole form.
     *
     * @param editable Whether the shown document IS the definition.
     */
    void setEditable(bool editable);

    /// Whether the shown document may install the geometry.
    [[nodiscard]] bool editable() const
    {
        return editable_;
    }

    /// The source the fields currently state.
    [[nodiscard]] robotstudio::kit::GeometrySource source() const;

    /// The placement the fields currently state.
    [[nodiscard]] robotstudio::kit::GeometryPlacement placement() const;

    /// The whole request: the source and its placement.
    [[nodiscard]] robotstudio::kit::GeometrySpec spec() const;

    /// The row the source combo currently names, or null before the first row is applied.
    [[nodiscard]] const robotstudio::kit::GeometryTypeInfo* currentType() const
    {
        return current_;
    }

    /**
     * @brief Chooses one geometry row by its token.
     *
     * @param token The row's stable token (`box`, `mesh`, ...); an unknown token does nothing.
     */
    void setSource(const vn::String& token);

    /**
     * @brief Puts the shape's dimensions into the fields without committing them.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder); ignored by a sphere.
     * @param z Depth (a box); ignored by the round primitives.
     */
    void setSize(double x, double y, double z);

    /**
     * @brief Puts the source's file path into the field without committing it.
     *
     * @param file The path the command will read.
     */
    void setFile(const vn::String& file);

    /**
     * @brief Puts the geometry's offset into the fields without committing it.
     *
     * @param x Offset x component, millimetres.
     * @param y Offset y component, millimetres.
     * @param z Offset z component, millimetres.
     */
    void setOffset(double x, double y, double z);

    /**
     * @brief Puts the geometry's rotation into the fields without committing it.
     *
     * @param x Rotation about X, degrees.
     * @param y Rotation about Y, degrees.
     * @param z Rotation about Z, degrees.
     */
    void setRotation(double x, double y, double z);

    /**
     * @brief Sets the Add button's text, so one form serves either slot.
     *
     * @param text The translated label the panel states.
     */
    void setAddText(const vn::String& text);

    /// The Add button's action: fires `on_add` when the form may install a geometry.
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

    /// Switches the fields to one row, remembering the values of the row being left.
    ///
    /// @param row The row to show; null shows nothing.
    void selectRow(const robotstudio::kit::GeometryTypeInfo* row);

    /// States which fields the chosen row reads, what each one is, and the sentence that says so.
    void updateSourceFields();

    /// The values the size and file fields currently carry.
    robotstudio::kit::GeometrySource typedValues() const;

    /// Lets the user pick a file; the form stores the path and never reads it.
    void pickFile();

  private:
    QComboBox*      source_{ nullptr };
    QLineEdit*      file_{ nullptr };
    QPushButton*    browse_{ nullptr };
    QDoubleSpinBox* size_[3]{};
    QDoubleSpinBox* offset_[3]{};
    QDoubleSpinBox* rotation_[3]{};
    QLabel*         hint_{ nullptr };
    QPushButton*    add_{ nullptr };
    bool            editable_{ false };
    /// The values typed for each row, so switching away and back does not throw them away.
    std::map<const robotstudio::kit::GeometryTypeInfo*, robotstudio::kit::GeometrySource> memory_;
    const robotstudio::kit::GeometryTypeInfo* current_{ nullptr };
    /// Swallows the wheel over every numeric field: a scroll through the dock never edits a definition draft.
    WheelGuard      guard_;
};

} // namespace robotstudio

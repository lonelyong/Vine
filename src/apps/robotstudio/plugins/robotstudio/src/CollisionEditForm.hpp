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
    explicit CollisionEditForm(QWidget* parent = nullptr)
      : QWidget(parent)
    {
        auto* grid = new QGridLayout(this);
        grid->setContentsMargins(8, 4, 8, 4);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);

        int row = 0;
        shape_ = new QComboBox(this);
        shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Box")));
        shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Cylinder")));
        shape_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Sphere")));
        auto* shape_row = new QHBoxLayout();
        shape_row->addWidget(shape_, 1);
        addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Shape"), shape_row);

        auto* size_row = new QHBoxLayout();
        for (int index = 0; index < 3; ++index) {
            size_[index] = new QDoubleSpinBox(this);
            size_[index]->setRange(0.001, 1.0e6);
            size_[index]->setDecimals(3);
            size_[index]->setSuffix(QStringLiteral(" mm"));
            size_[index]->setMinimumWidth(90);
            guard_.install(size_[index]);
            size_row->addWidget(size_[index]);
        }
        addRow(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Size"), size_row);

        // The sentence that names what the three numbers mean; a second row of captions would repeat this one.
        hint_ = new QLabel(this);
        hint_->setWordWrap(true);
        hint_->setEnabled(false); // muted: a hint, not a control
        grid->addWidget(hint_, row, 1);
        ++row;

        addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Offset"), offset_, QStringLiteral(" mm"));
        addTriple(*grid, row, vn::appfw::translate(u8"robotstudio", u8"Rotation"), rotation_, QStringLiteral(" °"));

        add_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Add collision body")), this);
        auto* buttons = new QHBoxLayout();
        buttons->addStretch(1);
        buttons->addWidget(add_);
        grid->addLayout(buttons, row, 0, 1, 2);
        grid->setRowStretch(++row, 1);

        QObject::connect(shape_, &QComboBox::currentIndexChanged, this, [this](int) { updateShapeFields(); });
        QObject::connect(add_, &QPushButton::clicked, this, [this]() { add(); });

        size_[0]->setValue(100.0);
        size_[1]->setValue(100.0);
        size_[2]->setValue(100.0);
        updateShapeFields();
        setEditable(false);
    }

  public:
    /// Fired when the user commits the body.
    std::function<void()> on_add;

    /**
     * @brief Enables or disables the whole form.
     *
     * @param editable Whether the shown document IS the definition.
     */
    void setEditable(bool editable)
    {
        editable_ = editable;
        shape_->setEnabled(editable);
        for (QDoubleSpinBox* box : size_) {
            box->setEnabled(false); // updateShapeFields() decides which of them the primitive reads
        }
        for (QDoubleSpinBox* box : offset_) {
            box->setEnabled(editable);
        }
        for (QDoubleSpinBox* box : rotation_) {
            box->setEnabled(editable);
        }
        add_->setEnabled(editable);
        updateShapeFields();
        setEnabled(editable);
    }

    /// Whether the shown document may install the body.
    [[nodiscard]] bool editable() const
    {
        return editable_;
    }

    /// The body the fields currently state.
    [[nodiscard]] robotstudio::kit::CollisionSpec spec() const
    {
        robotstudio::kit::CollisionSpec spec;
        spec.shape  = shape();
        spec.size   = { size_[0]->value(), size_[1]->value(), size_[2]->value() };
        spec.offset = { offset_[0]->value(), offset_[1]->value(), offset_[2]->value() };
        spec.rotation = { rotation_[0]->value(), rotation_[1]->value(), rotation_[2]->value() };
        return spec;
    }

    /// The chosen primitive.
    [[nodiscard]] robotstudio::kit::CollisionShape shape() const
    {
        switch (shape_->currentIndex()) {
            case 1:
                return robotstudio::kit::CollisionShape::Cylinder;
            case 2:
                return robotstudio::kit::CollisionShape::Sphere;
            case 0:
            default:
                return robotstudio::kit::CollisionShape::Box;
        }
    }

    /**
     * @brief Chooses one primitive (a case drives what the combo does).
     *
     * @param shape The primitive to state.
     */
    void setShape(robotstudio::kit::CollisionShape shape)
    {
        shape_->setCurrentIndex(shape == robotstudio::kit::CollisionShape::Cylinder
                                  ? 1
                                  : (shape == robotstudio::kit::CollisionShape::Sphere ? 2 : 0));
    }

    /**
     * @brief Puts the shape's dimensions into the fields without committing them.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder); ignored by a sphere.
     * @param z Depth (a box); ignored by the round primitives.
     */
    void setSize(double x, double y, double z)
    {
        size_[0]->setValue(x);
        size_[1]->setValue(y);
        size_[2]->setValue(z);
    }

    /**
     * @brief Puts the body's offset into the fields without committing it.
     *
     * @param x Offset x component, millimetres.
     * @param y Offset y component, millimetres.
     * @param z Offset z component, millimetres.
     */
    void setOffset(double x, double y, double z)
    {
        offset_[0]->setValue(x);
        offset_[1]->setValue(y);
        offset_[2]->setValue(z);
    }

    /**
     * @brief Puts the body's rotation into the fields without committing it.
     *
     * @param x Rotation about X, degrees.
     * @param y Rotation about Y, degrees.
     * @param z Rotation about Z, degrees.
     */
    void setRotation(double x, double y, double z)
    {
        rotation_[0]->setValue(x);
        rotation_[1]->setValue(y);
        rotation_[2]->setValue(z);
    }

    /// The Add button's action: fires `on_add` when the form may install a body.
    ///
    /// @return true when the callback was fired.
    bool add()
    {
        if (!editable_ || !on_add) {
            return false;
        }
        on_add();
        return true;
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
     * @param grid    The form's grid.
     * @param row     The grid row to fill; advanced by the call.
     * @param caption The translated caption.
     * @param boxes   Receives the three fields.
     * @param suffix  The unit appended to every field.
     */
    void addTriple(QGridLayout& grid, int& row, const vn::String& caption, QDoubleSpinBox* (&boxes)[3],
                   const QString& suffix)
    {
        auto* fields = new QHBoxLayout();
        for (int index = 0; index < 3; ++index) {
            boxes[index] = new QDoubleSpinBox(grid.parentWidget());
            boxes[index]->setRange(-1.0e9, 1.0e9);
            boxes[index]->setDecimals(3);
            boxes[index]->setSuffix(suffix);
            boxes[index]->setMinimumWidth(90);
            guard_.install(boxes[index]);
            fields->addWidget(boxes[index]);
        }
        addRow(grid, row, caption, fields);
    }

    /// States which size fields the chosen primitive reads, what each one is, and the sentence that says so.
    void updateShapeFields()
    {
        const robotstudio::kit::CollisionShape chosen = shape();
        const bool box      = chosen == robotstudio::kit::CollisionShape::Box;
        const bool cylinder = chosen == robotstudio::kit::CollisionShape::Cylinder;

        size_[0]->setEnabled(editable_);
        size_[1]->setEnabled(editable_ && (box || cylinder));
        size_[2]->setEnabled(editable_ && box);

        // One literal per branch, not a conditional inside translate(): the catalogue is extracted from what the call
        // states, and a conditional would leave two of these names untranslatable.
        size_[0]->setToolTip(productText(box ? vn::appfw::translate(u8"robotstudio", u8"Width (mm)")
                                               : vn::appfw::translate(u8"robotstudio", u8"Radius (mm)")));
        size_[1]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Height (mm)")));
        size_[2]->setToolTip(productText(vn::appfw::translate(u8"robotstudio", u8"Depth (mm)")));

        const vn::String hint =
          box ? vn::appfw::translate(u8"robotstudio", u8"Box: width \u00d7 height \u00d7 depth")
              : (cylinder ? vn::appfw::translate(u8"robotstudio", u8"Cylinder: radius and height")
                          : vn::appfw::translate(u8"robotstudio", u8"Sphere: one radius"));
        hint_->setText(productText(hint));
    }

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

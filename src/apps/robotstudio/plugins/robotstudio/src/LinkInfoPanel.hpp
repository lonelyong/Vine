#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QString>
#include <QStringList>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "PanelBase.hpp"
#include "RobotRenderView.hpp"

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
        rename_    = new QPushButton(robotText(vn::appfw::translate(u8"robotstudio", u8"Rename")), this);
        auto* name_row = new QHBoxLayout();
        name_row->addWidget(name_edit_, 1);
        name_row->addWidget(rename_);
        addRow(grid, row, vn::appfw::translate(u8"robotstudio", u8"Name"), name_row);

        parent_choice_ = new QComboBox(this);
        apply_parent_  = new QPushButton(robotText(vn::appfw::translate(u8"robotstudio", u8"Apply parent")), this);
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

        apply_ = new QPushButton(robotText(vn::appfw::translate(u8"robotstudio", u8"Apply joint")), this);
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
        initial_name_ = robotText(link.name());
        {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->setText(initial_name_);
        }

        // The combo lists every link and lets the kit refuse the impossible ones (this link, a descendant): a second
        // "what may be a parent" rule in the panel would be the answer the kit already owns (`G1`).
        initial_parent_ =
          robotText(joint != nullptr && joint->parentLink() != nullptr ? joint->parentLink()->name() : vn::String());
        parent_editable_ = editable && joint != nullptr;
        {
            const QSignalBlocker blocker(parent_choice_);
            parent_choice_->clear();
            for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : device.links()) {
                if (candidate != nullptr) {
                    parent_choice_->addItem(robotText(candidate->name()));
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
        grid->addWidget(new QLabel(robotText(caption), grid->parentWidget()), row, 0, Qt::AlignRight | Qt::AlignTop);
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

/**
 * @brief `robotstudio.dock.link_info`: the facts of the link the builder surfaces name, in three tabs.
 *
 * @details
 * - ONE LINK, ASKED EVERY TIME: the link is `PanelBase::builderLink()` of `builderDevice()` - the picked link, else
 *   the base link - so the panel needs no selection state of its own and the list, the picture and this panel agree
 *   (`2.9`, `G1`).
 * - THE TABS ARE THE REFERENCE TOOL'S GROUPING: General (identity and the chain around the link), Geometry (what the
 *   rigid body carries), Joint (the joint that positions the link), Visual (the link's visuals and the library entry
 *   each draws with). The inertial tab the reference has no counterpart here because the Vine model carries no mass or
 *   inertia tensor; the panel does not invent one (`G13`).
 * - THE FACTS ARE READ-ONLY; THE FORMS ARE THE EDIT: the tabs state what the definition holds, the form below them
 *   states a new link name and the joint's axis, limits and pose, and the Visual tab states which library entry one
 *   visual draws with. Each button dispatches `rename_link` / `set_joint` / `assign_visual_material` with those
 *   values, so the definition is still written by one command path and never by a widget (`C8`, `2.17`, `2.21`).
 * - ONLY A DEFINITION IS EDITABLE: a scene document shows a device it does not own, so the forms are disabled there;
 *   editing a scene's device is the device editor's job, exactly as the reference separates the two applications.
 * - A REFRESH REWRITES TEXT, NOT THE FORM: every label row is created once and `refresh()` hides the ones without a
 *   fact; the visual table keeps its rows while the same link with the same visual count is shown, so a pose change
 *   only rewrites cells and a pose signal can never tear down the widget that emitted it (`C17`, `P8`).
 */
class LinkInfoPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit LinkInfoPanel(QWidget* parent = nullptr)
      : PanelBase(new QWidget(parent))
    {
        auto* root = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(0, 0, 0, 0);

        auto* tabs = new QTabWidget(impl<QWidget>());

        auto* general = new QWidget(tabs);
        new QGridLayout(general);
        addPage(general, { Field::Name, Field::Device, Field::BaseFrame, Field::ParentLink, Field::ParentJoint,
                           Field::Virtual });
        tabs->addTab(general, robotText(vn::appfw::translate(u8"robotstudio", u8"General")));

        auto* geometry = new QWidget(tabs);
        new QGridLayout(geometry);
        addPage(geometry, { Field::Visuals, Field::Collisions, Field::Materials });
        tabs->addTab(geometry, robotText(vn::appfw::translate(u8"robotstudio", u8"Geometry")));

        auto* joint = new QWidget(tabs);
        new QGridLayout(joint);
        addPage(joint, { Field::Joint, Field::Type, Field::Axis, Field::Limits, Field::Value });
        tabs->addTab(joint, robotText(vn::appfw::translate(u8"robotstudio", u8"Joint")));

        // The reference builder's Visual tab: one row per visual of the shown link, with the library entry it draws
        // with, and the one edit the Vine model allows there - which entry that is (2.21). The geometry edit the
        // reference also offers (shape class, parameters, path) has no model support yet, so it is not invented.
        auto* visual_page = new QWidget(tabs);
        auto* visual_layout = new QVBoxLayout(visual_page);
        visual_layout->setContentsMargins(8, 8, 8, 8);
        visuals_ = new QTreeWidget(visual_page);
        visuals_->setColumnCount(3);
        visuals_->setHeaderLabels({ robotText(vn::appfw::translate(u8"robotstudio", u8"Visual")),
                                    robotText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                    robotText(vn::appfw::translate(u8"robotstudio", u8"Material")) });
        visuals_->setRootIsDecorated(false);
        visuals_->setUniformRowHeights(true);
        visuals_->setSelectionMode(QAbstractItemView::SingleSelection);
        visuals_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        visuals_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        visuals_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        visual_layout->addWidget(visuals_, 1);

        auto* assign_row = new QHBoxLayout();
        material_choice_ = new QComboBox(visual_page);
        assign_row->addWidget(material_choice_, 1);
        assign_ = new QPushButton(robotText(vn::appfw::translate(u8"robotstudio", u8"Apply material")), visual_page);
        assign_row->addWidget(assign_);
        visual_layout->addLayout(assign_row);
        tabs->addTab(visual_page, robotText(vn::appfw::translate(u8"robotstudio", u8"Visual")));

        QObject::connect(visuals_, &QTreeWidget::currentItemChanged, visuals_,
                         [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onVisualSelectionChanged(current); });
        QObject::connect(assign_, &QPushButton::clicked, assign_, [this] { applyVisualMaterial(); });

        root->addWidget(tabs, 1);

        // The editable half of the same two questions (2.17): a link's name, and the joint that carries it. The form
        // states values; the panel sends them as one command, so the definition is still written in one place.
        edit_ = new LinkEditForm(impl<QWidget>());
        edit_->on_rename       = [this]() { commitName(); };
        edit_->on_apply_parent = [this]() { commitParent(); };
        edit_->on_apply_joint  = [this]() { commitJoint(); };
        root->addWidget(edit_);

        refresh();
    }

  public:
    /**
     * @brief The value shown beside one caption.
     *
     * @param caption The English source caption (`"Name"`, `"Parent joint"`, ...).
     * @return The value's text; empty when the row is hidden or the caption is unknown.
     */
    QString valueText(const char* caption) const
    {
        const FieldLabels* field = find(caption);
        return field != nullptr ? field->value->text() : QString();
    }

    /**
     * @brief Whether one row carries a fact right now.
     *
     * @param caption The English source caption.
     * @return true when the row is shown.
     */
    bool fieldVisible(const char* caption) const
    {
        const FieldLabels* field = find(caption);
        return field != nullptr && !field->value->isHidden();
    }

    /**
     * @brief Renames the shown link through `rename_link`, as its Rename button does.
     *
     * @param name The new name; an empty one is rejected by the path and the shown name is restored.
     */
    void renameTo(const QString& name)
    {
        edit_->setNameText(name);
        commitName();
    }

    /**
     * @brief Commits the joint fields through `set_joint`, as its Apply button does.
     */
    void applyJointEdit()
    {
        commitJoint();
    }

    /**
     * @brief Re-parents the shown link through `set_link_parent`, as its Apply parent button does.
     *
     * @param parent The new parent link's name; a name the kit refuses leaves the definition as it is.
     */
    void reparentTo(const QString& parent)
    {
        edit_->setParentChoice(parent);
        commitParent();
    }

    /// The parent the form currently offers for the shown link.
    QString parentChoice() const
    {
        return edit_->parentChoice();
    }

    /// Whether the shown link has a parent to change (the base link does not).
    bool parentEditable() const
    {
        return edit_->parentEditable();
    }

  public:
    /// The Visual tab's row count: the shown link's visuals (0 when no link is shown).
    int visualRowCount() const
    {
        return visuals_->topLevelItemCount();
    }

    /**
     * @brief One Visual tab cell.
     *
     * @param row    The visual's row (its index in the link's list).
     * @param column 0 = index, 1 = shape, 2 = material.
     * @return The cell's text; empty for a row or column that does not exist.
     */
    QString visualRowText(int row, int column) const
    {
        const QTreeWidgetItem* item = visuals_->topLevelItem(row);
        return item != nullptr && column >= 0 && column < visuals_->columnCount() ? item->text(column) : QString();
    }

    /// Selects a visual row the way a click does.
    void selectVisualRow(int row)
    {
        visuals_->setCurrentItem(visuals_->topLevelItem(row));
    }

    /// Puts one library entry into the combo; an unknown name leaves no current entry.
    void setVisualMaterialChoice(const QString& name)
    {
        material_choice_->setCurrentIndex(material_choice_->findText(name));
        updateAssignState();
    }

    /// The library entry the combo currently offers for assignment.
    QString visualMaterialChoice() const
    {
        return material_choice_->currentText();
    }

    /// Whether this document is the definition the visual edits may install.
    bool visualEditable() const
    {
        return visual_editable_;
    }

    /// The Apply material button's action: `assign_visual_material` for the selected row and combo entry.
    bool applyVisualMaterial()
    {
        const int     row      = visuals_->indexOfTopLevelItem(visuals_->currentItem());
        const QString material = material_choice_->currentText();
        if (!visual_editable_ || row < 0 || material.isEmpty()) {
            return false;
        }
        return runEdit(u8"assign_visual_material",
                       vn::appfw::CommandArguments::fromValues(
                         { { u8"visual", vn::appfw::CommandValue(row) },
                           { u8"material", vn::appfw::CommandValue(commandText(material)) },
                           { u8"link", vn::appfw::CommandValue(commandText(shown_link_name_)) } }));
    }

  protected:
    void rebuild() override
    {
        refresh();
    }

    void onViewStateChanged() override
    {
        refresh(); // only label text and visibility change, so this is safe from inside a slider's signal
    }

  private:
    /// Every row this panel can show; the tab each belongs to is fixed in the constructor.
    enum class Field : std::size_t
    {
        Name,
        Device,
        BaseFrame,
        ParentLink,
        ParentJoint,
        Virtual,
        Visuals,
        Collisions,
        Materials,
        Joint,
        Type,
        Axis,
        Limits,
        Value,
        Count,
    };

    /// One caption and its value.
    struct FieldLabels {
        QLabel* caption{ nullptr };
        QLabel* value{ nullptr };
    };

    /**
     * @brief Creates one tab page's rows.
     *
     * @param page   The page widget; its grid layout receives the rows.
     * @param fields The rows this page shows, in order.
     */
    void addPage(QWidget* page, std::initializer_list<Field> fields)
    {
        auto* grid = static_cast<QGridLayout*>(page->layout());
        grid->setContentsMargins(8, 8, 8, 8);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);

        int row = 0;
        for (const Field field : fields) {
            FieldLabels& field_labels = fields_[static_cast<std::size_t>(field)];
            field_labels.caption      = new QLabel(robotText(captionOf(field)), page);
            field_labels.value        = new QLabel(page);
            field_labels.value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            grid->addWidget(field_labels.caption, row, 0, Qt::AlignRight | Qt::AlignTop);
            grid->addWidget(field_labels.value, row, 1);
            ++row;
        }
        grid->setRowStretch(row, 1);
    }

    /**
     * @brief Rewrites every row from the document and the view.
     *
     * @details
     * - It never replaces a widget, so both hooks call it (`C17`).
     */
    void refresh();

    /// Commits the name field as `rename_link`; a refusal puts the shown name back.
    void commitName();

    /// Commits the joint fields as `set_joint`; a refusal puts the shown values back.
    void commitJoint();

    /// Commits the parent field as `set_link_parent`; a refusal puts the shown parent back.
    void commitParent();

    /**
     * @brief Fills the Visual tab: the link's visuals, the library the combo offers and what the document allows.
     *
     * @details
     * - The rows are kept while the same link (by name, which a definition install preserves) shows the same number of
     *   visuals, so a pose change rewrites cells only and an assignment does not drop the selected row. The selected
     *   row index is the tab's one state and survives the rebuild a different link forces.
     *
     * @param device   The device owning the link.
     * @param link     The link whose visuals are listed.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     */
    void refreshVisuals(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link,
                        bool editable);

    /// Empties the Visual tab: there is no link to show.
    void clearVisuals();

    /**
     * @brief A user picked a visual row.
     *
     * @param current The new current item; null when there is none.
     */
    void onVisualSelectionChanged(QTreeWidgetItem* current);

    /// Enables the combo and the button the current document and row allow.
    void updateAssignState();

    /**
     * @brief The joint that carries one link.
     *
     * @param device The device that owns the link.
     * @param link   The link whose carrying joint is asked for.
     * @return The joint, or null for the base link.
     */
    static const vn::robotics::workcell::Joint* parentJointOf(const vn::robotics::workcell::Device& device,
                                                              const vn::robotics::workcell::Link& link);

    /// Hides every row: the next write shows the ones that carry a fact.
    void hideAll()
    {
        for (FieldLabels& field : fields_) {
            if (field.value != nullptr) {
                field.value->clear();
                field.caption->hide();
                field.value->hide();
            }
        }
    }

    /// Shows one row with its value.
    void setField(Field field, const QString& text)
    {
        FieldLabels& target = fields_[static_cast<std::size_t>(field)];
        if (target.value == nullptr) {
            return;
        }
        target.value->setText(text);
        target.caption->show();
        target.value->show();
    }

    void setField(Field field, const vn::String& text)
    {
        if (!text.empty()) {
            setField(field, robotText(text));
        }
    }

    void setField(Field field, std::size_t count)
    {
        setField(field, QString::number(static_cast<qulonglong>(count)));
    }

    /// The row behind a caption, or null.
    [[nodiscard]] const FieldLabels* find(const char* caption) const
    {
        const QString wanted = robotText(vn::appfw::translate("robotstudio", caption));
        for (const FieldLabels& field : fields_) {
            if (field.caption != nullptr && field.caption->text() == wanted) {
                return &field;
            }
        }
        return nullptr;
    }

    /**
     * @brief The translated caption of one row.
     *
     * @param field The row.
     * @return Its caption.
     */
    static vn::String captionOf(Field field)
    {
        switch (field) {
            case Field::Name:
                return vn::appfw::translate(u8"robotstudio", u8"Name");
            case Field::Device:
                return vn::appfw::translate(u8"robotstudio", u8"Device");
            case Field::BaseFrame:
                return vn::appfw::translate(u8"robotstudio", u8"Base frame");
            case Field::ParentLink:
                return vn::appfw::translate(u8"robotstudio", u8"Parent link");
            case Field::ParentJoint:
                return vn::appfw::translate(u8"robotstudio", u8"Parent joint");
            case Field::Virtual:
                return vn::appfw::translate(u8"robotstudio", u8"Virtual");
            case Field::Visuals:
                return vn::appfw::translate(u8"robotstudio", u8"Visuals");
            case Field::Collisions:
                return vn::appfw::translate(u8"robotstudio", u8"Collisions");
            case Field::Materials:
                return vn::appfw::translate(u8"robotstudio", u8"Materials");
            case Field::Joint:
                return vn::appfw::translate(u8"robotstudio", u8"Joint");
            case Field::Type:
                return vn::appfw::translate(u8"robotstudio", u8"Type");
            case Field::Axis:
                return vn::appfw::translate(u8"robotstudio", u8"Axis");
            case Field::Limits:
                return vn::appfw::translate(u8"robotstudio", u8"Limits");
            case Field::Value:
                return vn::appfw::translate(u8"robotstudio", u8"Current value");
            case Field::Count:
            default:
                return {};
        }
    }

    /**
     * @brief One visual's shape name, as the shape carries it.
     *
     * @param visual The visual.
     * @return The shape's name; empty when the visual has no shape or the shape is unnamed.
     */
    static QString shapeText(const vn::robotics::workcell::Visual& visual)
    {
        return visual.shape() != nullptr ? robotText(visual.shape()->name()) : QString();
    }

    /**
     * @brief One joint's axes as `(x, y, z)` triples, one per degree of freedom.
     *
     * @param joint The joint.
     * @return The text; empty when the joint has no degree of freedom.
     */
    static QString axisText(const vn::robotics::workcell::Joint& joint)
    {
        const QLocale locale;
        QStringList   parts;
        for (const vn::robotics::kinematics::DofInfo& dof : joint.dofInfos()) {
            parts << QStringLiteral("(%1, %2, %3)")
                       .arg(locale.toString(dof.axis.x, 'g', 4), locale.toString(dof.axis.y, 'g', 4),
                            locale.toString(dof.axis.z, 'g', 4));
        }
        return parts.join(QStringLiteral(" · "));
    }

    /**
     * @brief One joint's limits as `[lo, hi]` pairs, or "unbounded" per degree of freedom.
     *
     * @param joint The joint.
     * @return The text; empty when the joint has no degree of freedom.
     */
    static QString limitsText(const vn::robotics::workcell::Joint& joint)
    {
        const QLocale locale;
        QStringList   parts;
        for (const vn::robotics::kinematics::DofInfo& dof : joint.dofInfos()) {
            if (!dof.isBounded()) {
                parts << robotText(vn::appfw::translate(u8"robotstudio", u8"unbounded"));
                continue;
            }
            parts << QStringLiteral("[%1, %2]")
                       .arg(locale.toString(dof.lower, 'g', 4), locale.toString(dof.upper, 'g', 4));
        }
        return parts.join(QStringLiteral(" · "));
    }

    /**
     * @brief One joint's values in a scene state.
     *
     * @param joint The joint.
     * @param state The state that poses the device; may be null.
     * @return The values, locale formatted; empty when the joint has no degree of freedom or no state poses it.
     */
    static QString valueText(const vn::robotics::workcell::Joint& joint, const vn::robotics::kinematics::State* state)
    {
        if (state == nullptr) {
            return {};
        }
        const vn::robotics::kinematics::Q q = state->qstate(&joint).getQ(&joint);
        const QLocale                   locale;
        QStringList                     parts;
        for (std::size_t index = 0; index < q.size(); ++index) {
            parts << locale.toString(q[index], 'g', 6);
        }
        return parts.join(QStringLiteral(" · "));
    }

  private:
    LinkEditForm*                                                     edit_{ nullptr };
    QTreeWidget*                                                      visuals_{ nullptr };
    QComboBox*                                                        material_choice_{ nullptr };
    QPushButton*                                                      assign_{ nullptr };
    std::array<FieldLabels, static_cast<std::size_t>(Field::Count)> fields_{};

    /// The device and link the visual rows were built for: identity is by pointer and name, because a definition
    /// install replaces the links while the device object and the names survive.
    const vn::robotics::workcell::Device* shown_device_{ nullptr };
    QString                               shown_link_name_;
    std::size_t                           shown_visual_count_{ 0 };
    /// The row the user picked (0 when none): the Visual tab's one carried state.
    int                                   selected_visual_{ 0 };
    /// Whether the shown document is the definition the assignment may install.
    bool                                  visual_editable_{ false };
};

inline void LinkInfoPanel::refresh()
{
    hideAll();

    RobotDocument* document = this->document();
    if (document == nullptr) {
        edit_->clear();
        clearVisuals();
        setField(Field::Name, robotText(vn::appfw::translate(u8"robotstudio", u8"— (no current document)")));
        return;
    }

    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        edit_->clear();
        clearVisuals();
        setField(Field::Name, robotText(vn::appfw::translate(u8"robotstudio", u8"— (nothing selected)")));
        return;
    }

    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        edit_->clear();
        clearVisuals();
        setField(Field::Name, robotText(vn::appfw::translate(u8"robotstudio", u8"— (nothing selected)")));
        return;
    }

    const vn::robotics::workcell::Link* const link = links[index];
    const bool definition_document = document->definitionDevice() == device;
    setField(Field::Name, link->name());
    setField(Field::Device, device->name());
    if (link->baseFrame() != nullptr && !link->baseFrame()->name().empty()) {
        setField(Field::BaseFrame, link->baseFrame()->name());
    }

    const vn::robotics::workcell::Joint* parent_joint = parentJointOf(*device, *link);
    if (parent_joint != nullptr) {
        if (parent_joint->parentLink() != nullptr) {
            setField(Field::ParentLink, parent_joint->parentLink()->name());
        }
        setField(Field::ParentJoint, parent_joint->name());
    }

    const vn::String yes = vn::appfw::translate(u8"robotstudio", u8"Yes");
    const vn::String no  = vn::appfw::translate(u8"robotstudio", u8"No");
    setField(Field::Virtual, robotText(link->isVirtual() ? yes : no));
    setField(Field::Visuals, link->body().visuals().size());
    setField(Field::Collisions, link->body().collisions().size());

    QStringList materials;
    for (const vn::robotics::workcell::Visual& visual : link->body().visuals()) {
        const QString name = robotText(visual.materialName());
        if (!name.isEmpty() && !materials.contains(name)) {
            materials.append(name);
        }
    }
    if (!materials.isEmpty()) {
        setField(Field::Materials, materials.join(QStringLiteral(", ")));
    }

    if (parent_joint != nullptr) {
        setField(Field::Joint, parent_joint->name());
        setField(Field::Type, jointKindText(*parent_joint));

        // A joint with no degree of freedom (a flange) has no axis, no range and no value: those rows stay hidden
        // rather than showing an empty fact.
        if (const QString axis = axisText(*parent_joint); !axis.isEmpty()) {
            setField(Field::Axis, axis);
        }
        if (const QString limits = limitsText(*parent_joint); !limits.isEmpty()) {
            setField(Field::Limits, limits);
        }
        if (const QString value = valueText(*parent_joint, document->sceneSource().state); !value.isEmpty()) {
            setField(Field::Value, value);
        }
    }

    edit_->setLink(*link, parent_joint, definition_document, *device);
    refreshVisuals(*device, *link, definition_document);
}

inline const vn::robotics::workcell::Joint* LinkInfoPanel::parentJointOf(const vn::robotics::workcell::Device& device,
                                                                          const vn::robotics::workcell::Link& link)
{
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device.joints()) {
        if (joint != nullptr && joint->childLink() == &link) {
            return joint;
        }
    }
    return nullptr;
}

inline void LinkInfoPanel::commitName()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        return;
    }
    if (!edit_->nameChanged()) {
        return;
    }
    if (edit_->nameText().isEmpty()) {
        refresh(); // an empty name is not a rename; put the shown one back
        return;
    }

    const vn::robotics::workcell::Link* const link = links[index];
    const vn::String new_name = commandText(edit_->nameText());
    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(link->name()) },
        { vn::String(u8"name"), vn::appfw::CommandValue(new_name) } });
    if (!runEdit(u8"rename_link", arguments)) {
        refresh(); // the definition still holds the old name, so the field must show it
    }
}

inline void LinkInfoPanel::commitParent()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr || !edit_->parentChanged()) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        return;
    }

    const vn::String new_parent = commandText(edit_->parentChoice());
    if (new_parent.empty()) {
        refresh(); // nothing chosen is not a re-parent; put the shown parent back
        return;
    }

    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(links[index]->name()) },
        { vn::String(u8"parent"), vn::appfw::CommandValue(new_parent) } });
    if (!runEdit(u8"set_link_parent", arguments)) {
        refresh(); // the definition still hangs from the old parent
    }
}

inline void LinkInfoPanel::commitJoint()
{
    if (!edit_->jointChanged()) {
        return;
    }    const vn::robotics::workcell::Joint* const joint = edit_->joint();
    if (joint == nullptr) {
        return;
    }

    const robotstudio::kit::JointSpec spec = edit_->jointValue();
    const auto point = [](const vn::math::Vec3d& value) {
        return vn::math::Point3d(value.x, value.y, value.z);
    };

    const auto apply = [this](const vn::appfw::CommandArguments& arguments) {
        if (!runEdit(u8"set_joint", arguments)) {
            refresh(); // the definition still holds the old values
        }
    };

    if (joint->dofInfos().empty()) {
        // A fixed joint has no axis and no limits; stating one would be refused.
        apply(vn::appfw::CommandArguments::fromValues(
          { { vn::String(u8"joint"), vn::appfw::CommandValue(joint->name()) },
            { vn::String(u8"offset"), vn::appfw::CommandValue(point(spec.offset)) },
            { vn::String(u8"rotation"), vn::appfw::CommandValue(point(spec.rotation)) } }));
        return;
    }

    apply(vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"joint"), vn::appfw::CommandValue(joint->name()) },
        { vn::String(u8"axis"), vn::appfw::CommandValue(point(spec.axis)) },
        { vn::String(u8"offset"), vn::appfw::CommandValue(point(spec.offset)) },
        { vn::String(u8"rotation"), vn::appfw::CommandValue(point(spec.rotation)) },
        { vn::String(u8"lower"), vn::appfw::CommandValue(spec.lower) },
        { vn::String(u8"upper"), vn::appfw::CommandValue(spec.upper) } }));
}

inline void LinkInfoPanel::refreshVisuals(const vn::robotics::workcell::Device& device,
                                          const vn::robotics::workcell::Link& link, bool editable)
{
    const std::vector<vn::robotics::workcell::Visual>& visuals = link.body().visuals();

    // The combo offers the library on every refresh but keeps the user's choice: a definition install replaces the
    // library entries, and a choice that survived it is still the same name.
    const QString chosen = material_choice_->currentText();
    {
        const QSignalBlocker blocker(material_choice_);
        material_choice_->clear();
        for (const vn::robotics::workcell::DeviceMaterial& entry : device.materials()) {
            material_choice_->addItem(robotText(entry.name));
        }
        const int index = material_choice_->findText(chosen);
        if (index >= 0) {
            material_choice_->setCurrentIndex(index);
        }
        else if (material_choice_->count() > 0) {
            material_choice_->setCurrentIndex(0);
        }
    }

    const QString link_name = robotText(link.name());
    const bool    same_rows = shown_device_ == &device && shown_link_name_ == link_name &&
                              shown_visual_count_ == visuals.size() &&
                              visuals_->topLevelItemCount() == static_cast<int>(visuals.size());
    if (!same_rows) {
        const QSignalBlocker blocker(visuals_);
        visuals_->clear();
        for (std::size_t index = 0; index < visuals.size(); ++index) {
            auto* item = new QTreeWidgetItem(visuals_);
            item->setText(0, QString::number(static_cast<qulonglong>(index)));
            item->setText(1, shapeText(visuals[index]));
        }
        if (!visuals.empty()) {
            const int wanted = std::clamp(selected_visual_, 0, static_cast<int>(visuals.size()) - 1);
            visuals_->setCurrentItem(visuals_->topLevelItem(wanted));
        }
    }
    for (std::size_t index = 0; index < visuals.size(); ++index) {
        if (QTreeWidgetItem* item = visuals_->topLevelItem(static_cast<int>(index)); item != nullptr) {
            item->setText(2, robotText(visuals[index].materialName()));
        }
    }

    shown_device_       = &device;
    shown_link_name_    = link_name;
    shown_visual_count_ = visuals.size();
    visual_editable_    = editable;
    updateAssignState();
}

inline void LinkInfoPanel::clearVisuals()
{
    {
        const QSignalBlocker blocker(material_choice_);
        material_choice_->clear();
    }
    {
        const QSignalBlocker blocker(visuals_);
        visuals_->clear();
    }
    shown_device_       = nullptr;
    shown_link_name_.clear();
    shown_visual_count_ = 0;
    selected_visual_    = 0;
    visual_editable_    = false;
    updateAssignState();
}

inline void LinkInfoPanel::onVisualSelectionChanged(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        selected_visual_ = visuals_->indexOfTopLevelItem(current);
    }
    updateAssignState();
}

inline void LinkInfoPanel::updateAssignState()
{
    const bool has_choice = material_choice_->count() > 0 && material_choice_->currentIndex() >= 0;
    material_choice_->setEnabled(visual_editable_ && has_choice);
    assign_->setEnabled(visual_editable_ && has_choice && visuals_->currentItem() != nullptr);
}

} // namespace robotstudio

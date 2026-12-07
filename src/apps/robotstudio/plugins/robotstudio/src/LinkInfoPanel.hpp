#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include <QAbstractItemView>
#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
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
#include <vine/robotics/workcell/Collision.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "CollisionEditForm.hpp"
#include "FactRow.hpp"
#include "JointEditForm.hpp"
#include "JointUnits.hpp"
#include "LinkIdentityForm.hpp"
#include "PanelBase.hpp"
#include "ProductText.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.link_info`: the facts of the link the builder surfaces name, and the edits that change it.
 *
 * @details
 * - ONE LINK, ASKED EVERY TIME: the link is `PanelBase::builderLink()` of `builderDevice()` - the picked link, else
 *   the base link - so the panel needs no selection state of its own and the list, the picture and this panel agree
 *   (`2.9`, `G1`).
 * - IDENTITY STAYS ABOVE THE PAGES: a link's name and the link it hangs from are what every other surface addresses,
 *   so they sit in one strip that is always visible, not in a page or a form at the bottom (`2.34`, `G3`, `G12`).
 * - THE PAGES ARE THE SUBJECTS, AND EACH EDIT SITS BESIDE ITS FACTS: General (identity and the chain around the
 *   link), Geometry (what the rigid body carries, and the verbs that add or remove a collision body), Joint (the
 *   joint's facts and the form that edits them), Visual (the link's visuals and the library entry each draws with).
 *   The joint form is ON the Joint page rather than under every page, so a field and the fact it changes are read
 *   together (`2.34`).
 * - THE FACTS ARE READ-ONLY; THE FORMS ARE THE EDIT: `LinkIdentityForm` states a name and a parent, `JointEditForm`
 *   states the joint's axis, limits and pose, `CollisionEditForm` states a new body, and the Visual tab states which
 *   library entry one visual draws with. Each verb dispatches `rename_link` / `set_link_parent` / `set_joint` /
 *   `assign_visual_material` / `add_collision` / `remove_collision` with those values, so the definition is still still
 *   written by one command path and never by a widget (`C8`, `2.17`, `2.21`, `2.33`).
 * - ONLY A DEFINITION IS EDITABLE: a scene document shows a device it does not own, so every form is disabled and the
 *   panel says why once, above the pages (`2.34`).
 * - A REFRESH HAS TWO REASONS AND ONE FORM: `rebuild()` (the document's content changed) restates the facts and moves
 *   each form's baseline, so a draft survives an edit another panel commits; `onViewStateChanged()` (the selection or
 *   the pose moved) restates what moved and never touches a field. The SUBJECT - device, link name, editable - is
 *   resolved on every call and compared, so a different link fills the forms while the same link with a new pose does
 *   not (`2.31`, `G3`, `G11`).
 * - A REFRESH REWRITES TEXT, NOT THE TABLES: every label row is created once and `refresh()` hides the ones without a
 *   fact; the visual and collision tables keep their rows while the same link with the same count is shown, so a pose
 *   change only rewrites cells and a signal can never tear down the widget that emitted it (`C17`, `P8`). An empty
 *   table states that it is empty instead of leaving a blank frame.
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
        root->setSpacing(0);

        identity_ = new LinkIdentityForm(impl<QWidget>());
        root->addWidget(identity_);

        read_only_ = new QLabel(impl<QWidget>());
        read_only_->setWordWrap(true);
        read_only_->setContentsMargins(8, 0, 8, 4);
        read_only_->setEnabled(false); // muted: an explanation, not a control
        read_only_->hide();
        root->addWidget(read_only_);

        auto* tabs = new QTabWidget(impl<QWidget>());
        tabs->setDocumentMode(true);

        auto* general = new QWidget(tabs);
        new QGridLayout(general);
        addPage(general, { Field::Name, Field::Device, Field::BaseFrame, Field::ParentLink, Field::ParentJoint,
                           Field::Virtual });
        tabs->addTab(general, productText(vn::appfw::translate(u8"robotstudio", u8"General")));

        // Geometry states what the rigid body carries AND the verbs that change it: the collision table is a fact of
        // the link, so the form that adds a body belongs on the same page (`2.33`, `2.34`).
        auto* geometry      = new QWidget(tabs);
        auto* geometry_col  = new QVBoxLayout(geometry);
        geometry_col->setContentsMargins(8, 8, 8, 8);
        geometry_col->setSpacing(6);
        auto* geometry_facts = new QWidget(geometry);
        new QGridLayout(geometry_facts);
        addPage(geometry_facts, { Field::Visuals, Field::Collisions, Field::Materials });
        geometry_col->addWidget(geometry_facts);

        geometry_col->addWidget(makeSectionLabel(vn::appfw::translate(u8"robotstudio", u8"Collision bodies"), geometry));
        collision_empty_ = makeEmptyLabel(geometry);
        geometry_col->addWidget(collision_empty_);

        // The verbs sit above the table they act on, so a box that grows with the dock never separates a control from
        // its subject (`2.34`).
        collision_form_ = new CollisionEditForm(geometry);
        geometry_col->addWidget(collision_form_);

        remove_collision_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Remove body")), geometry);
        auto* remove_row  = new QHBoxLayout();
        remove_row->addStretch(1);
        remove_row->addWidget(remove_collision_);
        geometry_col->addLayout(remove_row);

        collisions_ = new QTreeWidget(geometry);
        collisions_->setColumnCount(5);
        collisions_->setHeaderLabels({ QStringLiteral("#"),
                                       productText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                       productText(vn::appfw::translate(u8"robotstudio", u8"Size (mm)")),
                                       productText(vn::appfw::translate(u8"robotstudio", u8"Offset (mm)")),
                                       productText(vn::appfw::translate(u8"robotstudio", u8"Rotation (°)")) });
        styleTable(collisions_);
        collisions_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        collisions_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        collisions_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        collisions_->header()->setSectionResizeMode(3, QHeaderView::Stretch);
        collisions_->header()->setSectionResizeMode(4, QHeaderView::Stretch);
        collisions_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        collisions_->setMinimumHeight(140);
        geometry_col->addWidget(collisions_, 1);
        tabs->addTab(geometry, productText(vn::appfw::translate(u8"robotstudio", u8"Geometry")));

        // Joint: the facts and the form that edits them, on one page (`2.34`).
        auto* joint      = new QWidget(tabs);
        auto* joint_col  = new QVBoxLayout(joint);
        joint_col->setContentsMargins(0, 0, 0, 0);
        joint_col->setSpacing(0);
        auto* joint_facts = new QWidget(joint);
        new QGridLayout(joint_facts);
        addPage(joint_facts, { Field::Joint, Field::Type, Field::Axis, Field::Limits, Field::Value });
        joint_col->addWidget(joint_facts);
        joint_form_ = new JointEditForm(joint);
        joint_col->addWidget(joint_form_, 1);
        tabs->addTab(joint, productText(vn::appfw::translate(u8"robotstudio", u8"Joint")));

        // Visual: one row per visual of the shown link, with the library entry it draws with, and the one edit the Vine
        // model allows there - which entry that is (`2.21`). The geometry edit the reference also offers (shape class,
        // parameters, path) has no model support yet, so it is not invented.
        auto* visual_page   = new QWidget(tabs);
        auto* visual_layout = new QVBoxLayout(visual_page);
        visual_layout->setContentsMargins(8, 8, 8, 8);
        visual_layout->setSpacing(6);
        visual_layout->addWidget(makeSectionLabel(vn::appfw::translate(u8"robotstudio", u8"Visuals"), visual_page));
        visual_empty_ = makeEmptyLabel(visual_page);
        visual_layout->addWidget(visual_empty_);

        // The assignment row is the table's own toolbar: above it, so the table can take the page's remaining height.
        auto* assign_row = new QHBoxLayout();
        material_choice_ = new QComboBox(visual_page);
        material_choice_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        assign_row->addWidget(material_choice_, 1);
        assign_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply material")), visual_page);
        assign_row->addWidget(assign_);
        visual_layout->addLayout(assign_row);

        visuals_ = new QTreeWidget(visual_page);
        visuals_->setColumnCount(3);
        visuals_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Visual")),
                                    productText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                    productText(vn::appfw::translate(u8"robotstudio", u8"Material")) });
        styleTable(visuals_);
        visuals_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        visuals_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        visuals_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        visuals_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        visuals_->setMinimumHeight(140);
        visual_layout->addWidget(visuals_, 1);
        tabs->addTab(visual_page, productText(vn::appfw::translate(u8"robotstudio", u8"Visual")));

        QObject::connect(visuals_, &QTreeWidget::currentItemChanged, visuals_,
                         [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onVisualSelectionChanged(current); });
        QObject::connect(collisions_, &QTreeWidget::currentItemChanged, collisions_,
                         [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onCollisionSelectionChanged(current); });
        QObject::connect(assign_, &QPushButton::clicked, assign_, [this] { applyVisualMaterial(); });
        QObject::connect(remove_collision_, &QPushButton::clicked, remove_collision_,
                         [this] { removeSelectedCollision(); });

        identity_->on_rename       = [this]() { commitName(); };
        identity_->on_apply_parent = [this]() { commitParent(); };
        joint_form_->on_apply      = [this]() { commitJoint(); };
        collision_form_->on_add    = [this]() { addCollision(); };

        root->addWidget(tabs, 1);

        tabs_       = tabs;
        joint_page_ = joint;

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
        const FactRow* row = findFact(fields_, caption);
        return row != nullptr ? factText(*row) : QString();
    }

    /**
     * @brief Whether one row carries a fact right now.
     *
     * @param caption The English source caption.
     * @return true when the row is shown.
     */
    bool fieldVisible(const char* caption) const
    {
        const FactRow* row = findFact(fields_, caption);
        return row != nullptr && factVisible(*row);
    }

    /**
     * @brief Renames the shown link through `rename_link`, as its Rename button does.
     *
     * @param name The new name; an empty or taken one is rejected by the path and the shown name is restored.
     */
    void renameTo(const QString& name)
    {
        identity_->setNameText(name);
        commitName();
    }

    /**
     * @brief Commits the joint fields through `set_joint`, as its Apply button does.
     */
    void applyJointEdit()
    {
        commitJoint();
    }

    /// Whether the Joint page is offered for the shown link (a link that hangs on no joint has none).
    bool jointPageVisible() const
    {
        return tabs_->isTabVisible(tabs_->indexOf(joint_page_));
    }

    /// The name the form currently holds; a draft the user has not committed counts.
    QString nameField() const
    {
        return identity_->nameText();
    }

    /**
     * @brief Puts a name into the form without committing it (a case drives the draft a user types).
     *
     * @param name The name to show in the field.
     */
    void putNameText(const QString& name)
    {
        identity_->setNameText(name);
    }

    /**
     * @brief Puts the joint's limits into the form without committing them; `applyJointEdit()` commits.
     *
     * @param lower The lower limit, in the joint's own display unit (degrees or millimetres).
     * @param upper The upper limit, in the joint's own display unit.
     */
    void putJointLimits(double lower, double upper)
    {
        joint_form_->setLimits(lower, upper);
    }

    /**
     * @brief Puts the joint's axis into the form without committing it; `applyJointEdit()` commits.
     *
     * @param x The axis' x component.
     * @param y The axis' y component.
     * @param z The axis' z component.
     */
    void putJointAxis(double x, double y, double z)
    {
        joint_form_->setAxis(x, y, z);
    }

    /**
     * @brief Re-parents the shown link through `set_link_parent`, as its Apply parent button does.
     *
     * @param parent The new parent link's name; a name the kit refuses leaves the definition as it is.
     */
    void reparentTo(const QString& parent)
    {
        identity_->setParentChoice(parent);
        commitParent();
    }

    /// The parent the form currently offers for the shown link.
    QString parentChoice() const
    {
        return identity_->parentChoice();
    }

    /// Whether the shown link has a parent to change (the base link does not).
    bool parentEditable() const
    {
        return identity_->parentEditable();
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

  public:
    /// The Geometry page's collision row count: the shown link's bodies (0 when no link is shown).
    int collisionRowCount() const
    {
        return collisions_->topLevelItemCount();
    }

    /**
     * @brief One collision table cell.
     *
     * @param row    The body's row (its index in the link's collision list).
     * @param column 0 = index, 1 = shape, 2 = size, 3 = offset, 4 = rotation.
     * @return The cell's text; empty for a row or column that does not exist.
     */
    QString collisionRowText(int row, int column) const
    {
        const QTreeWidgetItem* item = collisions_->topLevelItem(row);
        return item != nullptr && column >= 0 && column < collisions_->columnCount() ? item->text(column) : QString();
    }

    /// Selects a collision row the way a click does.
    void selectCollisionRow(int row)
    {
        collisions_->setCurrentItem(collisions_->topLevelItem(row));
    }

    /// Chooses the primitive the creation form states.
    void setCollisionShape(robotstudio::kit::CollisionShape shape)
    {
        collision_form_->setShape(shape);
    }

    /**
     * @brief Puts the new body's dimensions into the form without committing them.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder).
     * @param z Depth (a box).
     */
    void putCollisionSize(double x, double y, double z)
    {
        collision_form_->setSize(x, y, z);
    }

    /**
     * @brief Puts the new body's placement into the form without committing it.
     *
     * @param ox Offset x, millimetres.
     * @param oy Offset y, millimetres.
     * @param oz Offset z, millimetres.
     * @param rx Rotation about X, degrees.
     * @param ry Rotation about Y, degrees.
     * @param rz Rotation about Z, degrees.
     */
    void putCollisionPose(double ox, double oy, double oz, double rx, double ry, double rz)
    {
        collision_form_->setOffset(ox, oy, oz);
        collision_form_->setRotation(rx, ry, rz);
    }

    /// Whether this document is the definition the collision edits may install.
    bool collisionEditable() const
    {
        return collision_editable_;
    }

    /// The Add body button's action: `add_collision` with the form's primitive and placement.
    bool addCollision()
    {
        if (!collision_editable_ || shown_link_name_.isEmpty()) {
            return false;
        }
        const robotstudio::kit::CollisionSpec spec = collision_form_->spec();
        const char8_t*                   shape = u8"box";
        if (spec.shape == robotstudio::kit::CollisionShape::Cylinder) {
            shape = u8"cylinder";
        }
        else if (spec.shape == robotstudio::kit::CollisionShape::Sphere) {
            shape = u8"sphere";
        }

        // The body is appended, so the new row is the last one; naming it before the edit lets the refresh that follows
        // the install select what was just created.
        selected_collision_ = collisions_->topLevelItemCount();
        return runEdit(u8"add_collision",
                       vn::appfw::CommandArguments::fromValues(
                         { { u8"shape", vn::appfw::CommandValue(vn::String(shape)) },
                           { u8"size", vn::appfw::CommandValue(vn::math::Point3d(spec.size.x, spec.size.y, spec.size.z)) },
                           { u8"offset",
                             vn::appfw::CommandValue(vn::math::Point3d(spec.offset.x, spec.offset.y, spec.offset.z)) },
                           { u8"rotation",
                             vn::appfw::CommandValue(vn::math::Point3d(spec.rotation.x, spec.rotation.y, spec.rotation.z)) },
                           { u8"owner", vn::appfw::CommandValue(commandText(shown_link_name_)) } }));
    }

    /// The Remove body button's action: `remove_collision` for the selected row.
    bool removeSelectedCollision()
    {
        const int row = collisions_->indexOfTopLevelItem(collisions_->currentItem());
        if (!collision_editable_ || row < 0 || shown_link_name_.isEmpty()) {
            return false;
        }
        selected_collision_ = row;
        return runEdit(u8"remove_collision",
                       vn::appfw::CommandArguments::fromValues(
                         { { u8"collision", vn::appfw::CommandValue(row) },
                           { u8"owner", vn::appfw::CommandValue(commandText(shown_link_name_)) } }));
    }

  protected:
    void rebuild() override
    {
        refresh(Refresh::Content);
    }

    void onViewStateChanged() override
    {
        // A pose or a selection moved. The facts and the Value row follow, and the forms keep the drafts they hold: only
        // a different subject - another link picked - fills them again (`2.31`).
        refresh(Refresh::ViewState);
    }

  private:
    /// Why the panel is refreshing: the document moved, or only the view's state did.
    enum class Refresh {
        /// The document's content changed (this panel's edit, another panel's, or a reload).
        Content,
        /// The selection or the pose moved; the facts follow, the forms' fields do not.
        ViewState,
    };

    /// What this panel shows: the device, the link and whether the document may install an edit.
    struct Subject {
        /// The device the link belongs to.
        const vn::robotics::workcell::Device* device{ nullptr };
        /// The link's name, which a definition install preserves (`2.16`).
        vn::String link_name;
        /// The link's index in the device's list; a resolution detail, not part of the identity.
        std::uint32_t link_index{ kNoLink };
        /// Whether this document IS the definition (a scene's device is shown, never edited).
        bool editable{ false };
        /// Whether there is anything to show at all.
        bool shown{ false };

        /**
         * @brief Whether two resolutions name the same link of the same device.
         *
         * @param other The resolution to compare with.
         * @return true when the forms would state the same subject.
         */
        [[nodiscard]] bool operator==(const Subject& other) const
        {
            return shown == other.shown && device == other.device && link_name == other.link_name &&
                   editable == other.editable;
        }
    };

    /// Every row this panel can show; the page each belongs to is fixed in the constructor.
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

    /**
     * @brief Creates one page's fact rows.
     *
     * @param page   The widget holding the rows; its grid layout receives them.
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
            fields_[static_cast<std::size_t>(field)] = addFactRow(page, *grid, row, captionOf(field));
            ++row;
        }
        grid->setRowStretch(row, 1);
    }

    /**
     * @brief Creates a section heading for a table.
     *
     * @param caption The translated heading.
     * @param parent  The widget the label belongs to.
     * @return The label, created once and never replaced.
     */
    static QLabel* makeSectionLabel(const vn::String& caption, QWidget* parent)
    {
        auto* label = new QLabel(productText(caption), parent);
        QFont font  = label->font();
        font.setBold(true);
        label->setFont(font);
        return label;
    }

    /**
     * @brief Creates the sentence an empty table shows.
     *
     * @param parent The widget the label belongs to.
     * @return The label, hidden until the table it explains is empty.
     */
    static QLabel* makeEmptyLabel(QWidget* parent)
    {
        auto* label = new QLabel(parent);
        label->setWordWrap(true);
        label->setEnabled(false); // muted: an explanation, not a control
        label->hide();
        return label;
    }

    /**
     * @brief States the look both tables share, once.
     *
     * @param table The table to style.
     */
    static void styleTable(QTreeWidget* table)
    {
        table->setRootIsDecorated(false);
        table->setUniformRowHeights(true);
        table->setAlternatingRowColors(true);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setFrameShape(QFrame::NoFrame);
    }

    /**
     * @brief Rewrites every row from the document and the view.
     *
     * @details
     * - It never replaces a widget, so both hooks call it (`C17`).
     *
     * @param kind   Whether the document's content moved or only the view's state.
     * @param reseed true to fill the forms from the definition even when the subject did not change - the answer after
     *               an edit this panel just stated, whose install may have normalized what the fields hold.
     */
    void refresh(Refresh kind = Refresh::Content, bool reseed = false);

    /**
     * @brief The device, link and editability this panel would show right now.
     *
     * @return The resolved subject; `shown` is false when there is nothing to show.
     */
    [[nodiscard]] Subject resolveSubject();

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

    /**
     * @brief Fills the Geometry page's collision table from the shown link.
     *
     * @details
     * - The rows are kept under the same rule as the Visual tab's: same device, same link, same count (`C17`, `P8`), so
     *   adding a body appends one row and removing one drops it, while a pose change only rewrites cells.
     *
     * @param device   The device owning the link.
     * @param link     The link whose bodies are listed.
     * @param editable Whether this document IS the definition.
     */
    void refreshCollisions(const vn::robotics::workcell::Device& device, const vn::robotics::workcell::Link& link,
                           bool editable);

    /// Empties the Visual tab: there is no link to show.
    void clearVisuals();

    /// Empties the collision table and the creation form: there is no link to show.
    void clearCollisions();

    /**
     * @brief A user picked a visual row.
     *
     * @param current The new current item; null when there is none.
     */
    void onVisualSelectionChanged(QTreeWidgetItem* current);

    /**
     * @brief A user picked a collision row.
     *
     * @param current The new current item; null when there is none.
     */
    void onCollisionSelectionChanged(QTreeWidgetItem* current);

    /// Enables the material combo and the Apply button the current document and row allow.
    void updateAssignState();

    /// Enables the collision verbs and states which tables are empty.
    void updateCollisionState();

    /// Hides every row: the next write shows the ones that carry a fact.
    void hideAll()
    {
        hideFacts(fields_);
    }

    /// Shows one row with its value; an empty one leaves the row hidden, like every fact row.
    void setField(Field field, const QString& text)
    {
        showFact(fields_[static_cast<std::size_t>(field)], text);
    }

    void setField(Field field, const vn::String& text)
    {
        showFact(fields_[static_cast<std::size_t>(field)], text);
    }

    void setField(Field field, std::size_t count)
    {
        showFact(fields_[static_cast<std::size_t>(field)], count);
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
        return visual.shape() != nullptr ? productText(visual.shape()->name()) : QString();
    }

    /**
     * @brief One collision body's shape, stated as the primitive it is.
     *
     * @details
     * - A body this product can create is named by the primitive's own word; a body a package carries as a mesh, a BREP
     *   or a point cloud is named by its family, because pretending it is a box would misreport geometry the check uses
     *   (`G4`).
     *
     * @param collision The collision body.
     * @return The shape's name; a dash when the body carries no shape.
     */
    static QString collisionShapeText(const vn::robotics::workcell::Collision& collision)
    {
        if (const std::optional<robotstudio::kit::CollisionSpec> spec = robotstudio::kit::collisionSpec(collision);
            spec.has_value()) {
            switch (spec->shape) {
                case robotstudio::kit::CollisionShape::Cylinder:
                    return productText(vn::appfw::translate(u8"robotstudio", u8"Cylinder"));
                case robotstudio::kit::CollisionShape::Sphere:
                    return productText(vn::appfw::translate(u8"robotstudio", u8"Sphere"));
                case robotstudio::kit::CollisionShape::Box:
                default:
                    return productText(vn::appfw::translate(u8"robotstudio", u8"Box"));
            }
        }

        const vn::intrusive_ptr<vn::models::Shape>& shape = collision.shape();
        if (shape == nullptr) {
            return QStringLiteral("—");
        }
        switch (shape->shapeType()) {
            case vn::models::ShapeType::TriangleMesh:
            case vn::models::ShapeType::QuadMesh:
            case vn::models::ShapeType::MixedMesh:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Mesh"));
            case vn::models::ShapeType::Brep:
                return productText(vn::appfw::translate(u8"robotstudio", u8"BREP"));
            case vn::models::ShapeType::PointCloud:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Point cloud"));
            default:
                return QStringLiteral("—");
        }
    }

    /**
     * @brief One collision body's own dimensions, in the primitive's own reading.
     *
     * @param collision The collision body.
     * @return `width × height × depth`, `r, h` or `r`; a dash for a body no spec can state.
     */
    static QString collisionSizeText(const vn::robotics::workcell::Collision& collision)
    {
        const std::optional<robotstudio::kit::CollisionSpec> spec = robotstudio::kit::collisionSpec(collision);
        if (!spec.has_value()) {
            return QStringLiteral("—");
        }
        const QLocale locale;
        const auto    number = [&locale](double value) { return locale.toString(value, 'g', 4); };
        switch (spec->shape) {
            case robotstudio::kit::CollisionShape::Cylinder:
                return QStringLiteral("r %1, h %2").arg(number(spec->size.x), number(spec->size.y));
            case robotstudio::kit::CollisionShape::Sphere:
                return QStringLiteral("r %1").arg(number(spec->size.x));
            case robotstudio::kit::CollisionShape::Box:
            default:
                return QStringLiteral("%1 × %2 × %3")
                  .arg(number(spec->size.x), number(spec->size.y), number(spec->size.z));
        }
    }

    /**
     * @brief A body's placement as one triple.
     *
     * @param collision The collision body.
     * @param rotation  true to state the extrinsic-XYZ rotation in degrees, false the offset in millimetres.
     * @return `x, y, z`; a dash for a body no spec can state.
     */
    static QString collisionPoseText(const vn::robotics::workcell::Collision& collision, bool rotation)
    {
        const std::optional<robotstudio::kit::CollisionSpec> spec = robotstudio::kit::collisionSpec(collision);
        if (!spec.has_value()) {
            return QStringLiteral("—");
        }
        const QLocale locale;
        const auto    number = [&locale](double value) { return locale.toString(value, 'g', 4); };
        const vn::math::Vec3d& value = rotation ? spec->rotation : spec->offset;
        return QStringLiteral("%1, %2, %3").arg(number(value.x), number(value.y), number(value.z));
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
     * @brief One joint's limits as `[lo, hi]` pairs in the joint's own unit, or "unbounded" per degree of freedom.
     *
     * @param joint The joint.
     * @return The text; empty when the joint has no degree of freedom.
     */
    static QString limitsText(const vn::robotics::workcell::Joint& joint)
    {
        QStringList parts;
        for (const vn::robotics::kinematics::DofInfo& dof : joint.dofInfos()) {
            if (!dof.isBounded()) {
                parts << productText(vn::appfw::translate(u8"robotstudio", u8"unbounded"));
                continue;
            }
            const UnitSpec units = jointUnits(dof.type);
            parts << QStringLiteral("[%1, %2]").arg(units.text(dof.lower), units.text(dof.upper));
        }
        return parts.join(QStringLiteral(" · "));
    }

    /**
     * @brief One joint's values in a scene state, in the joint's own unit.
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
        QStringList                     parts;
        for (std::size_t index = 0; index < q.size(); ++index) {
            const vn::robotics::kinematics::DofType type =
              index < joint.dofInfos().size() ? joint.dofInfos()[index].type : vn::robotics::kinematics::DofType::RevoluteJoint;
            parts << jointUnits(type).text(q[index]);
        }
        return parts.join(QStringLiteral(" · "));
    }

  private:
    LinkIdentityForm*                                                 identity_{ nullptr };
    /// The sentence a scene instance shows once; hidden while the document is the definition.
    QLabel*                                                           read_only_{ nullptr };
    QTabWidget*                                                       tabs_{ nullptr };
    QWidget*                                                          joint_page_{ nullptr };
    QTreeWidget*                                                      visuals_{ nullptr };
    QLabel*                                                           visual_empty_{ nullptr };
    QComboBox*                                                        material_choice_{ nullptr };
    QPushButton*                                                      assign_{ nullptr };
    QTreeWidget*                                                      collisions_{ nullptr };
    QLabel*                                                           collision_empty_{ nullptr };
    QPushButton*                                                      remove_collision_{ nullptr };
    CollisionEditForm*                                                collision_form_{ nullptr };
    JointEditForm*                                                    joint_form_{ nullptr };
    std::array<FactRow, static_cast<std::size_t>(Field::Count)>       fields_{};

    /// The subject the facts and the forms currently state; a resolution that differs fills the forms again (`2.31`).
    Subject subject_;

    /// The device and link the visual rows were built for: identity is by pointer and name, because a definition
    /// install replaces the links while the device object and the names survive.
    const vn::robotics::workcell::Device* shown_device_{ nullptr };
    QString                               shown_link_name_;
    std::size_t                           shown_visual_count_{ 0 };
    std::size_t                           shown_collision_count_{ 0 };
    /// The row the user picked (0 when none): each table's one carried state.
    int                                   selected_visual_{ 0 };
    int                                   selected_collision_{ 0 };
    /// Whether the shown document is the definition the visual / collision edits may install.
    bool                                  visual_editable_{ false };
    bool                                  collision_editable_{ false };
};

inline LinkInfoPanel::Subject LinkInfoPanel::resolveSubject()
{
    Subject subject;

    RoboticsDocument* document = this->document();
    if (document == nullptr) {
        return subject;
    }
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        return subject;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        return subject;
    }

    subject.device     = device;
    subject.link_name  = links[index]->name();
    subject.link_index = index;
    subject.editable   = document->definitionDevice() == device;
    subject.shown      = true;
    return subject;
}

inline void LinkInfoPanel::refresh(Refresh kind, bool reseed)
{
    hideAll();

    RoboticsDocument* document        = this->document();
    const Subject     subject         = resolveSubject();
    const bool        subject_changed = !(subject == subject_);
    subject_                          = subject;

    if (!subject.shown) {
        identity_->clear();
        joint_form_->clear();
        clearVisuals();
        clearCollisions();
        tabs_->setTabVisible(tabs_->indexOf(joint_page_), false);
        read_only_->hide();
        const vn::String sentence = document == nullptr
                                      ? vn::appfw::translate(u8"robotstudio", u8"— (no current document)")
                                      : vn::appfw::translate(u8"robotstudio", u8"— (nothing selected)");
        setField(Field::Name, sentence);
        return;
    }

    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = subject.device->links();
    const vn::robotics::workcell::Link* const                     link  = links[subject.link_index];
    const vn::robotics::workcell::Joint* parent_joint                  = kit::carrierJoint(*subject.device, *link);

    // The Joint page states a joint; the base link hangs on none, so its page is hidden rather than left blank (2.31).
    tabs_->setTabVisible(tabs_->indexOf(joint_page_), parent_joint != nullptr);

    // A scene instance is read-only; the sentence says why once, above the pages, instead of leaving the user to guess
    // from disabled fields.
    read_only_->setText(
      productText(vn::appfw::translate(u8"robotstudio", u8"Read-only: a scene shows a device its definition owns.")));
    read_only_->setVisible(!subject.editable);

    setField(Field::Name, link->name());
    setField(Field::Device, subject.device->name());
    if (link->baseFrame() != nullptr && !link->baseFrame()->name().empty()) {
        setField(Field::BaseFrame, link->baseFrame()->name());
    }

    if (parent_joint != nullptr) {
        if (parent_joint->parentLink() != nullptr) {
            setField(Field::ParentLink, parent_joint->parentLink()->name());
        }
        setField(Field::ParentJoint, parent_joint->name());
    }

    const vn::String yes = vn::appfw::translate(u8"robotstudio", u8"Yes");
    const vn::String no  = vn::appfw::translate(u8"robotstudio", u8"No");
    setField(Field::Virtual, productText(link->isVirtual() ? yes : no));
    setField(Field::Visuals, link->visuals().size());
    setField(Field::Collisions, link->collisions().size());

    QStringList materials;
    for (const vn::robotics::workcell::Visual& visual : link->visuals()) {
        const QString name = productText(visual.materialName());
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
        if (const QString value = valueText(*parent_joint, &document->state()); !value.isEmpty()) {
            setField(Field::Value, value);
        }
    }

    // A different link fills the forms; the same link keeps the drafts a view-state refresh must not touch, and a
    // content refresh moves the baselines under them (`2.31`). `reseed` forces the definition's answer after this
    // panel's own edit.
    if (subject_changed || reseed) {
        identity_->setLink(*link, parent_joint, subject.editable, *subject.device);
        joint_form_->setJoint(parent_joint, subject.editable);
    }
    else if (kind == Refresh::Content) {
        identity_->rebase(*link, parent_joint, subject.editable, *subject.device);
        joint_form_->rebase(parent_joint, subject.editable);
    }
    refreshVisuals(*subject.device, *link, subject.editable);
    refreshCollisions(*subject.device, *link, subject.editable);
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
    if (!identity_->nameChanged()) {
        return;
    }
    if (identity_->nameText().isEmpty()) {
        refresh(Refresh::Content, true); // an empty name is not a rename; put the shown one back
        return;
    }

    const vn::robotics::workcell::Link* const link = links[index];
    const vn::String new_name = commandText(identity_->nameText());
    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(link->name()) },
        { vn::String(u8"name"), vn::appfw::CommandValue(new_name) } });
    if (!runEdit(u8"rename_link", arguments)) {
        refresh(Refresh::Content, true); // the definition still holds the old name, so the field must show it
    }
}

inline void LinkInfoPanel::commitParent()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr || !identity_->parentChanged()) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        return;
    }

    const vn::String new_parent = commandText(identity_->parentChoice());
    if (new_parent.empty()) {
        refresh(Refresh::Content, true); // nothing chosen is not a re-parent; put the shown parent back
        return;
    }

    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(links[index]->name()) },
        { vn::String(u8"parent"), vn::appfw::CommandValue(new_parent) } });
    if (!runEdit(u8"set_link_parent", arguments)) {
        refresh(Refresh::Content, true); // the definition still hangs from the old parent
    }
}

inline void LinkInfoPanel::commitJoint()
{
    if (!joint_form_->jointChanged()) {
        return;
    }
    const vn::robotics::workcell::Joint* const joint = joint_form_->joint();
    if (joint == nullptr) {
        return;
    }

    const robotstudio::kit::JointSpec spec = joint_form_->jointValue();
    const auto point = [](const vn::math::Vec3d& value) {
        return vn::math::Point3d(value.x, value.y, value.z);
    };

    if (joint->dofInfos().empty()) {
        // A fixed joint has no axis and no limits; stating one would be refused.
        if (!runEdit(u8"set_joint",
                     vn::appfw::CommandArguments::fromValues(
                       { { vn::String(u8"joint"), vn::appfw::CommandValue(joint->name()) },
                         { vn::String(u8"offset"), vn::appfw::CommandValue(point(spec.offset)) },
                         { vn::String(u8"rotation"), vn::appfw::CommandValue(point(spec.rotation)) } }))) {
            refresh(Refresh::Content, true); // the definition still holds the old values
            return;
        }
    }
    else if (!runEdit(u8"set_joint",
                      vn::appfw::CommandArguments::fromValues(
                        { { vn::String(u8"joint"), vn::appfw::CommandValue(joint->name()) },
                          { vn::String(u8"axis"), vn::appfw::CommandValue(point(spec.axis)) },
                          { vn::String(u8"offset"), vn::appfw::CommandValue(point(spec.offset)) },
                          { vn::String(u8"rotation"), vn::appfw::CommandValue(point(spec.rotation)) },
                          { vn::String(u8"lower"), vn::appfw::CommandValue(spec.lower) },
                          { vn::String(u8"upper"), vn::appfw::CommandValue(spec.upper) } }))) {
        refresh(Refresh::Content, true); // the definition still holds the old values
        return;
    }

    // The install answered the kit's own normalization (a unit axis, limits in order): the form states the definition,
    // not the draft that was just spent.
    refresh(Refresh::Content, true);
}

inline void LinkInfoPanel::refreshVisuals(const vn::robotics::workcell::Device& device,
                                          const vn::robotics::workcell::Link& link, bool editable)
{
    const std::vector<vn::robotics::workcell::Visual>& visuals = link.visuals();

    // The combo offers the library on every refresh but keeps the user's choice: a definition install replaces the
    // library entries, and a choice that survived it is still the same name.
    const QString chosen = material_choice_->currentText();
    {
        const QSignalBlocker blocker(material_choice_);
        material_choice_->clear();
        for (const vn::robotics::workcell::DeviceMaterial& entry : device.materials()) {
            material_choice_->addItem(productText(entry.name));
        }
        const int index = material_choice_->findText(chosen);
        if (index >= 0) {
            material_choice_->setCurrentIndex(index);
        }
        else if (material_choice_->count() > 0) {
            material_choice_->setCurrentIndex(0);
        }
    }

    const QString link_name = productText(link.name());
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
            item->setText(2, productText(visuals[index].materialName()));
        }
    }

    shown_device_       = &device;
    shown_link_name_    = link_name;
    shown_visual_count_ = visuals.size();
    visual_editable_    = editable;
    visual_empty_->setText(
      productText(vn::appfw::translate(u8"robotstudio", u8"No visuals on this link.")));
    visual_empty_->setVisible(visuals.empty());
    updateAssignState();
}

inline void LinkInfoPanel::refreshCollisions(const vn::robotics::workcell::Device& device,
                                             const vn::robotics::workcell::Link& link, bool editable)
{
    const std::vector<vn::robotics::workcell::Collision>& collisions = link.collisions();
    const QString link_name = productText(link.name());

    const bool same_rows = shown_device_ == &device && shown_link_name_ == link_name &&
                           shown_collision_count_ == collisions.size() &&
                           collisions_->topLevelItemCount() == static_cast<int>(collisions.size());
    if (!same_rows) {
        const QSignalBlocker blocker(collisions_);
        collisions_->clear();
        for (std::size_t index = 0; index < collisions.size(); ++index) {
            auto* item = new QTreeWidgetItem(collisions_);
            item->setText(0, QString::number(static_cast<qulonglong>(index)));
            item->setText(1, collisionShapeText(collisions[index]));
            item->setText(2, collisionSizeText(collisions[index]));
            item->setText(3, collisionPoseText(collisions[index], false));
            item->setText(4, collisionPoseText(collisions[index], true));
            for (int column = 0; column < collisions_->columnCount(); ++column) {
                item->setToolTip(column, item->text(column)); // a stretched column elides a long triple
            }
        }
        if (!collisions.empty()) {
            const int wanted = std::clamp(selected_collision_, 0, static_cast<int>(collisions.size()) - 1);
            collisions_->setCurrentItem(collisions_->topLevelItem(wanted));
        }
    }
    else {
        for (std::size_t index = 0; index < collisions.size(); ++index) {
            if (QTreeWidgetItem* item = collisions_->topLevelItem(static_cast<int>(index)); item != nullptr) {
                item->setText(1, collisionShapeText(collisions[index]));
                item->setText(2, collisionSizeText(collisions[index]));
                item->setText(3, collisionPoseText(collisions[index], false));
                item->setText(4, collisionPoseText(collisions[index], true));
            }
        }
    }

    shown_device_            = &device;
    shown_collision_count_   = collisions.size();
    collision_editable_      = editable;
    collision_empty_->setText(
      editable ? productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies yet."))
               : productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies on this link.")));
    collision_empty_->setVisible(collisions.empty());
    updateCollisionState();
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
    visual_empty_->hide();
    updateAssignState();
}

inline void LinkInfoPanel::clearCollisions()
{
    {
        const QSignalBlocker blocker(collisions_);
        collisions_->clear();
    }
    shown_collision_count_ = 0;
    selected_collision_    = 0;
    collision_editable_    = false;
    collision_empty_->hide();
    updateCollisionState();
}

inline void LinkInfoPanel::onVisualSelectionChanged(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        selected_visual_ = visuals_->indexOfTopLevelItem(current);
    }
    updateAssignState();
}

inline void LinkInfoPanel::onCollisionSelectionChanged(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        selected_collision_ = collisions_->indexOfTopLevelItem(current);
    }
    updateCollisionState();
}

inline void LinkInfoPanel::updateAssignState()
{
    const bool has_choice = material_choice_->count() > 0 && material_choice_->currentIndex() >= 0;
    material_choice_->setEnabled(visual_editable_ && has_choice);
    assign_->setEnabled(visual_editable_ && has_choice && visuals_->currentItem() != nullptr);
}

inline void LinkInfoPanel::updateCollisionState()
{
    remove_collision_->setEnabled(collision_editable_ && collisions_->currentItem() != nullptr);
    collision_form_->setEditable(collision_editable_);
}

} // namespace robotstudio

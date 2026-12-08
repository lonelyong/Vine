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

#include "GeometryEditForm.hpp"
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
 *   link), Joint (the joint's facts and the form that edits them), Visual (the link's visual geometries, the library
 *   entry each draws with, and the form that appends one) and Collision (the link's collision geometries and the form
 *   that appends one). A page is named for the SLOT it shows; the editor is the same `GeometryEditForm` on both,
 *   because a visual and a collision are the same geometry in two slots (`2.33`, `G1`).
 * - THE FACTS ARE READ-ONLY; THE FORMS ARE THE EDIT: `LinkIdentityForm` states a name and a parent, `JointEditForm`
 *   states the joint's axis, limits and pose, `GeometryEditForm` states a new geometry, and the Visual page states
 *   which library entry one visual draws with. Each verb dispatches `rename_link` / `set_link_parent` / `set_joint` /
 *   `assign_visual_material` / `add_visual` / `remove_visual` / `add_collision` / `remove_collision` with those values,
 *   so the definition is still written by one command path and never by a widget (`C8`, `2.17`, `2.21`, `2.33`).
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
    explicit LinkInfoPanel(QWidget* parent = nullptr);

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
    bool applyVisualMaterial();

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

    /// Chooses the geometry source the collision form states.
    void setCollisionSource(const vn::String& token)
    {
        collision_form_->setSource(token);
    }

    /**
     * @brief Puts the new body's file path into the form without committing it.
     *
     * @param file The path the command will read.
     */
    void setCollisionFile(const vn::String& file)
    {
        collision_form_->setFile(file);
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

    /// The Add body button's action: `add_collision` with the form's source and placement.
    bool addCollision();

    /// The Remove body button's action: `remove_collision` for the selected row.
    bool removeSelectedCollision();

    /// The Replace body button's action: `set_collision` for the selected row with the form's geometry.
    bool replaceSelectedCollision();

    /// The Visual page's Add action: `add_visual` with the form's source and placement.
    bool addVisual();

    /// The Visual page's Remove action: `remove_visual` for the selected row.
    bool removeSelectedVisual();

    /// The Visual page's Replace action: `set_visual` for the selected row with the form's geometry.
    bool replaceSelectedVisual();

    /// Chooses the geometry source the visual form states.
    void setVisualSource(const vn::String& token)
    {
        visual_form_->setSource(token);
    }

    /**
     * @brief Puts the new visual's file path into the form without committing it.
     *
     * @param file The path the command will read.
     */
    void setVisualFile(const vn::String& file)
    {
        visual_form_->setFile(file);
    }

    /**
     * @brief Puts the new visual's dimensions into the form without committing them.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder).
     * @param z Depth (a box).
     */
    void putVisualSize(double x, double y, double z)
    {
        visual_form_->setSize(x, y, z);
    }

    /**
     * @brief Puts the new visual's placement into the form without committing it.
     *
     * @param ox Offset x, millimetres.
     * @param oy Offset y, millimetres.
     * @param oz Offset z, millimetres.
     * @param rx Rotation about X, degrees.
     * @param ry Rotation about Y, degrees.
     * @param rz Rotation about Z, degrees.
     */
    void putVisualPose(double ox, double oy, double oz, double rx, double ry, double rz)
    {
        visual_form_->setOffset(ox, oy, oz);
        visual_form_->setRotation(rx, ry, rz);
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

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
    void addPage(QWidget* page, std::initializer_list<Field> fields);

    /**
     * @brief Creates a section heading for a table.
     *
     * @param caption The translated heading.
     * @param parent  The widget the label belongs to.
     * @return The label, created once and never replaced.
     */
    static QLabel* makeSectionLabel(const vn::String& caption, QWidget* parent);

    /**
     * @brief Creates the sentence an empty table shows.
     *
     * @param parent The widget the label belongs to.
     * @return The label, hidden until the table it explains is empty.
     */
    static QLabel* makeEmptyLabel(QWidget* parent);

    /**
     * @brief States the look both tables share, once.
     *
     * @param table The table to style.
     */
    static void styleTable(QTreeWidget* table);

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

    /**
     * @brief Dispatches one geometry command with the geometry the form states.
     *
     * @details
     * - ONE DISPATCH FOR FOUR COMMANDS: `add_collision` / `set_collision` / `add_visual` / `set_visual` state the same
     *   geometry and differ only in which list receives it and whether it replaces a row, so the values a form
     *   produces become one call here (`2.37`, `G1`).
     * - THE ROW THE CHOSEN KIND READS IS STATED, NOT BOTH: a primitive reads `size` and a mesh reads `input`, and the
     *   declaration cannot express that choice, so the panel states the one the row reads (`G4`).
     * - A FILE SOURCE IS DISPATCHED DETACHED: the command reads it on a worker, and waiting on the application thread
     *   would deadlock the main-thread hop; a primitive completes without suspension, so its row appears at once.
     *
     * @param command The command name (`add_collision`, `set_collision`, `add_visual`, `set_visual`).
     * @param spec    The geometry the form states.
     * @param row     The geometry to replace - its parameter name and its row - or nothing to append one.
     * @return true when a call was dispatched; false when nothing could name an owner or a source.
     */
    bool dispatchGeometry(const vn::String& command, const robotstudio::kit::GeometrySpec& spec,
                          const std::optional<std::pair<vn::String, int>>& row);

    /// The link the tables show, or null when no link is shown.
    [[nodiscard]] const vn::robotics::workcell::Link* shownLink() const;

    /**
     * @brief Puts the geometry of one row of the shown link into its page's form.
     *
     * @details
     * - A CLICK STATES THE ROW: the form is the page's one editor, so selecting a row fills it with what the row holds
     *   and the Replace button rewrites that geometry instead of appending another (`2.37`, `G3`).
     * - A STORED SHAPE NOT THIS BUILD MAKES STATES NOTHING: a BREP or a point cloud has no row in `geometryTypes()`,
     *   so there is no source to state and no replacement this build could build (`2.36`, `RS19`).
     * - A STORED MESH HAS NO PATH: the model's mesh carries none, so the file field is cleared and the user states the
     *   file again when a mesh is replaced (`2.36`).
     *
     * @param form   The page's geometry form.
     * @param link   The link the tables show.
     * @param row    The row's index in the slot's list; a row outside it does nothing.
     * @param visual true reads the visual slot, false the collision slot.
     */
    static void putRowInForm(GeometryEditForm& form, const vn::robotics::workcell::Link& link, int row, bool visual);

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
    static vn::String captionOf(Field field);

    /**
     * @brief One visual's shape name, as the shape carries it.
     *
     * @param visual The visual.
     * @return The shape's name; empty when the visual has no shape or the shape is unnamed.
     */
    static QString shapeText(const vn::robotics::workcell::Visual& visual);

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
    static QString collisionShapeText(const vn::robotics::workcell::Collision& collision);

    /**
     * @brief One collision body's own dimensions, in the primitive's own reading.
     *
     * @param collision The collision body.
     * @return `width × height × depth`, `r, h` or `r`; a dash for a body no spec can state.
     */
    static QString collisionSizeText(const vn::robotics::workcell::Collision& collision);

    /**
     * @brief A body's placement as one triple.
     *
     * @param collision The collision body.
     * @param rotation  true to state the extrinsic-XYZ rotation in degrees, false the offset in millimetres.
     * @return `x, y, z`; a dash for a body no spec can state.
     */
    static QString collisionPoseText(const vn::robotics::workcell::Collision& collision, bool rotation);

    /**
     * @brief One joint's axes as `(x, y, z)` triples, one per degree of freedom.
     *
     * @param joint The joint.
     * @return The text; empty when the joint has no degree of freedom.
     */
    static QString axisText(const vn::robotics::workcell::Joint& joint);

    /**
     * @brief One joint's limits as `[lo, hi]` pairs in the joint's own unit, or "unbounded" per degree of freedom.
     *
     * @param joint The joint.
     * @return The text; empty when the joint has no degree of freedom.
     */
    static QString limitsText(const vn::robotics::workcell::Joint& joint);

    /**
     * @brief One joint's values in a scene state, in the joint's own unit.
     *
     * @param joint The joint.
     * @param state The state that poses the device; may be null.
     * @return The values, locale formatted; empty when the joint has no degree of freedom or no state poses it.
     */
    static QString valueText(const vn::robotics::workcell::Joint& joint, const vn::robotics::kinematics::State* state);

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
    QPushButton*                                                      replace_collision_{ nullptr };
    QPushButton*                                                      remove_visual_{ nullptr };
    QPushButton*                                                      replace_visual_{ nullptr };
    GeometryEditForm*                                                 visual_form_{ nullptr };
    GeometryEditForm*                                                 collision_form_{ nullptr };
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





} // namespace robotstudio

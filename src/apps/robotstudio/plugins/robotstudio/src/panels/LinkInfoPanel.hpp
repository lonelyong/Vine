#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>

#include <QComboBox>
#include <QString>
#include <QTreeWidget>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "FactRow.hpp"
#include "LinkInfoGeometryPage.hpp"
#include "LinkInfoJointPage.hpp"
#include "LinkInfoOpticsPage.hpp"
#include "PanelBase.hpp"

QT_BEGIN_NAMESPACE
namespace Ui
{
class LinkInfoPanel;
}
QT_END_NAMESPACE

class QLineEdit;

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.link_info`: the facts of the link the builder surfaces name, and the edits that change it.
 *
 * @details
 * - ONE LINK, ASKED EVERY TIME: the link is `PanelBase::builderLink()` of `builderDevice()` - the picked link, else
 *   the base link - so the panel needs no selection state of its own and the list, the picture and this panel agree
 *   (`2.9`, `G1`).
 * - NOTHING SITS ABOVE THE PAGES: the panel is one tab widget and four pages, so every fact and every field has a page
 *   that names it. What a link IS (its name and the facts of the device it belongs to) is the `Basic` page, because a
 *   name is basic information and not a header; the joint that carries the link is the `Joint` page's subject; the two
 *   geometry slots are the `Visual` and `Collision` pages (`2.34`, `G3`, `G12`).
 * - FOUR PAGE CLASSES, FOUR SUBJECTS: `LinkInfoJointPage` (`JointPage` inside this class) owns the Joint page - its
 *   two disabled choices and its fields; `LinkInfoGeometryPage` (`GeometryPage`) owns one geometry page and is
 *   instantiated twice, because a visual and a collision are different subjects with one reading; and
 *   `LinkInfoOpticsPage` (`OpticsPage`) owns what a SCANNER link is and sees with, offered only for a scanner
 *   definition (`2.46`). This class owns what they share: the resolved subject, the read-only facts, the document and
 *   the verbs that write it (`2.34`, `2.35`, `G1`, `G12`).
 * - A NAME APPLIES WHEN IT IS COMMITTED, AND THE PARENT AND THE KIND ARE FIXED: the name field is the `rename_link`
 *   request itself - Enter or the focus leaving the field dispatches it - and a refusal puts the definition's name
 *   back. A link's parent and the kind of the joint that carries it are stated at creation (`add_link`) and never
 *   edited here, so the `Joint` page states them as two DISABLED choices: the widget says which value the fact holds
 *   and which values the vocabulary offers, and no edit path exists behind it (`2.34`, `C8`, `G4`).
 * - EACH PAGE HOLDS ITS OWN TREE, AND ONE WIDGET IS SHARED: the arrangement is `LinkInfoPanel.ui`, and the two geometry
 *   pages each own the fields of their slot - a visual and a collision are different subjects (an approximation, a
 *   surface with a library entry), so a form shared between them would tie two pages to one layout. The one thing the
 *   pages share is `PlacementEdit`, the six X/Y/Z + roll/pitch/yaw boxes whose meaning and input rule are identical
 *   wherever they appear (`2.34`, `G5`, `G8`).
 * - THE FACTS ARE READ-ONLY; THE FIELDS ARE THE EDIT: every field the pages own dispatches one command (`rename_link` /
 *   `set_joint` / `assign_visual_material` / `add_visual` / `set_visual` / `remove_visual` / `add_collision` /
 *   `set_collision` / `remove_collision`) with the values the page states, so the definition is still written by one
 *   command path and never by a widget (`C8`, `2.17`, `2.21`, `2.33`).
 * - ONLY A DEFINITION IS EDITABLE: a scene document shows a device it does not own, so every page states its fields
 *   read-only and the panel says why once, below the pages (`2.34`).
 * - A REFRESH HAS TWO REASONS AND ONE PATH: `rebuild()` (the document's content changed) restates the facts and moves
 *   each baseline, so a draft survives an edit another panel commits; `onViewStateChanged()` (the selection or the pose
 *   moved) restates what moved and never touches a field. The SUBJECT - device, link name, editable - is resolved on
 *   every call and compared, so a different link fills the fields while the same link with a new pose does not
 *   (`2.31`, `G3`, `G11`).
 * - ONE REFRESH IS NAMED STEPS IN ONE ORDER: `showNothing()` answers when there is nothing to show; otherwise
 *   `showPages()` says which pages the subject has, `stateFacts()` rewrites the captions' values,
 *   `stateFields()` decides what each editable field may keep, and the page classes state their own tables and fields. A
 *   reader can name the step that answered a question, instead of reconstructing which half of one long function ran
 *   (`G3`, `G11`).
 * - A REFRESH REWRITES TEXT, NOT THE TABLES: every label row is created once and a refresh hides the ones without a
 *   fact; the pages keep their rows while the same link shows the same count, so a pose change only rewrites cells and
 *   a signal can never tear down the widget that emitted it (`C17`, `P8`).
 */
class LinkInfoPanel final : public PanelBase {
  private:
    /// The two page classes carry the panel's name in their files; these aliases are how this class names them.
    using GeometryPage = LinkInfoGeometryPage;
    /// The Joint page's class.
    using JointPage = LinkInfoJointPage;
    /// The Optics page's class.
    using OpticsPage = LinkInfoOpticsPage;

  public:
    /**
     * @brief Builds the pages from `LinkInfoPanel.ui`; nothing is shown until `follow()` names a document.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit LinkInfoPanel(QWidget* parent = nullptr);

    /// Releases the widget tree the .ui file builds.
    ~LinkInfoPanel() override;

  public:
    /**
     * @brief The value shown beside one caption.
     *
     * @param caption The English source caption (`"Name"`, `"Parent joint"`, ...).
     * @return The value's text; empty when the row is hidden or the caption is unknown.
     */
    [[nodiscard]] QString valueText(const char* caption) const;

    /**
     * @brief Whether one row carries a fact right now.
     *
     * @param caption The English source caption.
     * @return true when the row is shown.
     */
    [[nodiscard]] bool fieldVisible(const char* caption) const;

    /// The sentence shown instead of the pages when no link is shown; empty while a link is shown.
    [[nodiscard]] QString emptyText() const;

    /**
     * @brief Renames the shown link through `rename_link`, as committing the name field does.
     *
     * @param name The new name; an empty or taken one is rejected by the path and the shown name is restored.
     */
    void renameTo(const QString& name);

    /// The name the field currently holds; a draft the user has not committed counts.
    [[nodiscard]] QString nameField() const;

    /**
     * @brief Puts a name into the field without committing it (a case drives the draft a user types).
     *
     * @param name The name to show in the field.
     */
    void putNameText(const QString& name);

    /// Commits the joint fields through `set_joint`, as leaving one of them does.
    void applyJointEdit();

    /// Whether the Joint page is offered for the shown link (a link that hangs on no joint has none).
    [[nodiscard]] bool jointPageVisible() const;

    /**
     * @brief Puts the joint's limits into the fields without committing them; `applyJointEdit()` commits.
     *
     * @param lower The lower limit, in the joint's own display unit (degrees or millimetres).
     * @param upper The upper limit, in the joint's own display unit.
     */
    void putJointLimits(double lower, double upper);

    /**
     * @brief Puts the joint's velocity limit into the field without committing it; `applyJointEdit()` commits.
     *
     * @param value The velocity in the joint's own display unit per second (degrees/s or millimetres/s).
     */
    void putJointVelocity(double value);

    /**
     * @brief Puts the joint's acceleration limit into the field without committing it; `applyJointEdit()` commits.
     *
     * @param value The acceleration in the joint's own display unit per second squared.
     */
    void putJointAcceleration(double value);

    /**
     * @brief Puts the joint's axis into the fields without committing it; `applyJointEdit()` commits.
     *
     * @param x The axis' x component.
     * @param y The axis' y component.
     * @param z The axis' z component.
     */
    void putJointAxis(double x, double y, double z);

  public:
    /// The Visual page's row count: the shown link's visuals (0 when no link is shown).
    [[nodiscard]] int visualRowCount() const;

    /**
     * @brief One Visual page cell.
     *
     * @param row    The visual's row (its index in the link's list).
     * @param column 0 = index, 1 = shape, 2 = material.
     * @return The cell's text; empty for a row or column that does not exist.
     */
    [[nodiscard]] QString visualRowText(int row, int column) const;

    /// Selects a visual row the way a click does.
    void selectVisualRow(int row);

    /// Puts one library entry into the combo; an unknown name leaves no current entry.
    void setVisualMaterialChoice(const QString& name);

    /// The library entry the combo currently offers for assignment.
    [[nodiscard]] QString visualMaterialChoice() const;

    /// Whether this document is the definition the visual edits may install.
    [[nodiscard]] bool visualEditable() const;

    /// The material combo's action: `assign_visual_material` for the selected row and the picked entry.
    bool applyVisualMaterial();

    /// The Visual page's Add action: appends the default geometry and selects it.
    bool addVisual();

    /**
     * @brief Appends the product's default geometry to one page's slot and selects it.
     *
     * @details
     * - ADD IS NOT A DRAFT: the list is the subject and the fields edit the row the table selected, so a new entry is
     *   the table's first kind at the product's default size, and the user then edits it live (`2.34`, `G3`).
     *
     * @param slot Which page appends the row.
     * @return true when the document installed the new geometry.
     */
    bool appendDefaultGeometry(GeometryPage::Slot slot);

    /// The Visual page's Remove action: `removeVisual` for the selected row.
    bool removeSelectedVisual();

    /**
     * @brief Changes the selected visual's kind and commits it, as picking one does.
     *
     * @param token The row's stable token (`box`, `mesh`, ...); an unknown token does nothing.
     */
    void applyVisualKind(const vn::String& token);

    /**
     * @brief States the selected visual's file path and commits it, as finishing the field does.
     *
     * @param file The path the command will read.
     */
    void applyVisualFile(const vn::String& file);

    /**
     * @brief States the selected visual's dimensions and commits them, as finishing a field does.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder).
     * @param z Depth (a box).
     */
    void applyVisualSize(double x, double y, double z);

    /**
     * @brief States the selected visual's placement and commits it, as finishing a field does.
     *
     * @param ox Offset x, millimetres.
     * @param oy Offset y, millimetres.
     * @param oz Offset z, millimetres.
     * @param rx Rotation about X, degrees.
     * @param ry Rotation about Y, degrees.
     * @param rz Rotation about Z, degrees.
     */
    void applyVisualPose(double ox, double oy, double oz, double rx, double ry, double rz);

  public:
    /// The Collision page's row count: the shown link's bodies (0 when no link is shown).
    [[nodiscard]] int collisionRowCount() const;

    /**
     * @brief One collision table cell.
     *
     * @param row    The body's row (its index in the link's collision list).
     * @param column 0 = index, 1 = shape, 2 = size, 3 = offset, 4 = rotation.
     * @return The cell's text; empty for a row or column that does not exist.
     */
    [[nodiscard]] QString collisionRowText(int row, int column) const;

    /// Selects a collision row the way a click does.
    void selectCollisionRow(int row);

    /**
     * @brief Changes the selected body's kind and commits it, as picking one does.
     *
     * @param token The row's stable token (`box`, `mesh`, ...); an unknown token does nothing.
     */
    void applyCollisionKind(const vn::String& token);

    /**
     * @brief States the selected body's file path and commits it, as finishing the field does.
     *
     * @param file The path the command will read.
     */
    void applyCollisionFile(const vn::String& file);

    /**
     * @brief States the selected body's dimensions and commits them, as finishing a field does.
     *
     * @param x Width (a box), radius (a cylinder or a sphere).
     * @param y Height (a box or a cylinder).
     * @param z Depth (a box).
     */
    void applyCollisionSize(double x, double y, double z);

    /**
     * @brief States the selected body's placement and commits it, as finishing a field does.
     *
     * @param ox Offset x, millimetres.
     * @param oy Offset y, millimetres.
     * @param oz Offset z, millimetres.
     * @param rx Rotation about X, degrees.
     * @param ry Rotation about Y, degrees.
     * @param rz Rotation about Z, degrees.
     */
    void applyCollisionPose(double ox, double oy, double oz, double rx, double ry, double rz);

    /// Whether this document is the definition the collision edits may install.
    [[nodiscard]] bool collisionEditable() const;

    /// The Collision page's Add action: appends the default geometry and selects it.
    bool addCollision();

    /// The Collision page's Remove action: `removeCollision` for the selected row.
    bool removeSelectedCollision();

    /// Whether the Optics page is offered for the shown subject (a scanner definition only).
    [[nodiscard]] bool opticsPageVisible() const;

    /// The role entry the Optics page shows.
    [[nodiscard]] int opticsRoleIndex() const;

    /// How many role entries the Optics page offers.
    [[nodiscard]] int opticsRoleCount() const;

    /**
     * @brief Selects one role in the Optics page and commits, the way picking an entry does.
     *
     * @param index The entry's index in the role choice.
     */
    void selectOpticsRole(int index);

    /// Whether the Optics page's pinhole fields may be written.
    [[nodiscard]] bool opticsNumbersEnabled() const;

    /**
     * @brief One pinhole number of the Optics page, in the order the page lists them.
     *
     * @param index The number's index.
     * @return The value the field shows.
     */
    [[nodiscard]] double opticsNumber(int index) const;

    /**
     * @brief Writes one pinhole number and commits, the way a finished field does.
     *
     * @param index The number's index.
     * @param value The value to store.
     */
    void putOpticsNumber(int index, double value);

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// Why the panel is refreshing: the document moved, or only the view's state did.
    enum class Refresh {
        /// The document's content changed (this panel's edit, another panel's, or a reload).
        Content,
        /// The selection or the pose moved; the facts follow, the fields do not.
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
         * @return true when the pages would state the same subject.
         */
        [[nodiscard]] bool operator==(const Subject& other) const
        {
            return shown == other.shown && device == other.device && link_name == other.link_name &&
                   editable == other.editable;
        }
    };

    /// Every fact row this panel shows; the page each belongs to is fixed in the constructor.
    enum class Field : std::size_t
    {
        Device,
        BaseFrame,
        Virtual,
        ParentJoint,
        Axis,
        Limits,
        Value,
        Visuals,
        Materials,
        Collisions,
        Count,
    };

    /**
     * @brief One geometry page, by slot.
     *
     * @param slot Which page.
     * @return The page; both exist once the .ui file's widgets have been handed over.
     */
    [[nodiscard]] GeometryPage& page(GeometryPage::Slot slot);

    /**
     * @brief One geometry page, by slot, read-only.
     *
     * @param slot Which page.
     * @return The page.
     */
    [[nodiscard]] const GeometryPage& page(GeometryPage::Slot slot) const;

    /// The Joint page.
    [[nodiscard]] JointPage& jointPage();

    /// The Joint page, read-only.
    [[nodiscard]] const JointPage& jointPage() const;

    /**
     * @brief Writes every word the pages show and mutes the sentences that explain a field.
     *
     * @details
     * - The `.ui` file holds the arrangement and NO text, so every literal here goes through `vn::appfw::translate()`
     *   with the `robotstudio` context - the one context the build extracts (`2.34`, `appfw-translation.md`).
     * - A symbol is not a word: the axis letters are written as they read in every catalogue.
     */
    void buildVocabulary();

    /// Hands the .ui file's widgets to the three pages, which create the one widget each owns.
    void buildPages();

    /// Creates every page's fact rows, which only their values change afterwards (`C17`).
    void buildFactPages();

    /// Gives the two geometry tables their headers, their look and their column rules.
    void buildTables();

    /// Connects the name field and binds each page's one action to the panel's write path.
    void connectActions();

    /**
     * @brief Creates one page's fact rows.
     *
     * @param page   The widget holding the rows; its grid layout receives them.
     * @param fields The rows this page shows, in order.
     */
    void addPage(QWidget* page, std::initializer_list<Field> fields);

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
     * @param reseed true to fill the fields from the definition even when the subject did not change - the answer after
     *               an edit this panel just stated, whose install may have normalized what the fields hold.
     */
    void refresh(Refresh kind = Refresh::Content, bool reseed = false);

    /**
     * @brief Answers a refresh that has nothing to show: no current document, or no link picked.
     *
     * @details
     * - It is the one place that says WHY there is nothing, and the one place that empties the pages: a page that kept
     *   a device pointer while showing the sentence would let the next refresh believe its rows still belong to it
     *   (`G1`, `G11`).
     *
     * @param document The current document; null when none is open.
     */
    void showNothing(RoboticsDocument* document);

    /**
     * @brief Shows the pages the subject has and says whether this document is the definition.
     *
     * @param subject      The link being shown.
     * @param parent_joint The joint that carries it; null for the base link, which has no `Joint` page.
     */
    void showPages(const Subject& subject, const vn::robotics::workcell::Joint* parent_joint);

    /**
     * @brief Rewrites every fact row of the shown link and its joint.
     *
     * @details
     * - A fact the document does not have is hidden, never blanked: the rows are created once and only rewritten
     *   (`C17`). The Joint page's two disabled choices are facts of the joint, so they are stated here too.
     *
     * @param document     The current document (the `Current value` fact is the document's pose).
     * @param subject      The link being shown.
     * @param link         The link itself.
     * @param parent_joint The joint that carries it; null leaves the joint facts hidden.
     */
    void stateFacts(const RoboticsDocument& document, const Subject& subject,
                    const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* parent_joint);

    /**
     * @brief Fills the editable fields from the definition, keeping the drafts this refresh's reason allows.
     *
     * @details
     * - A different link fills them; the same link keeps what the user typed, and a content refresh moves the baselines
     *   under a draft so it survives an edit another panel commits (`2.31`).
     *
     * @param kind            Whether the document's content moved or only the view's state.
     * @param reseed          true to state the definition even when the subject did not change - the answer after this
     *                        panel's own edit, whose install may have normalized what the fields hold.
     * @param subject_changed Whether the refresh resolved a different link.
     * @param link            The link being shown.
     * @param parent_joint    The joint that carries it; null for the base link.
     * @param device          The device owning the link.
     * @param editable        Whether this document IS the definition.
     */
    void stateFields(Refresh kind, bool reseed, bool subject_changed, const vn::robotics::workcell::Link& link,
                     const vn::robotics::workcell::Joint* parent_joint, const vn::robotics::workcell::Device& device,
                     bool editable);

    /**
     * @brief The device, link and editability this panel would show right now.
     *
     * @return The resolved subject; `shown` is false when there is nothing to show.
     */
    [[nodiscard]] Subject resolveSubject();

    /// Commits the name field as `rename_link`; a refusal puts the shown name back.
    /**
     * @brief Writes the role the Optics page shows through the document's verb, and restates on a refusal.
     *
     * @param role The role to store.
     */
    void applyLinkRole(kit::LinkRole role);

    /// Writes the pinhole numbers the Optics page shows through the document's verb.
    void applyPinhole();

    void commitName();

    /// Commits the joint fields as `set_joint`; a refusal puts the shown values back.
    void commitJoint();

    /**
     * @brief Fills the name field from the link, keeping a draft the user typed when asked to.
     *
     * @param link       The link the builder surfaces name.
     * @param keep_edits true to leave a name the user changed alone.
     */
    void applyNameBaseline(const vn::robotics::workcell::Link& link, bool keep_edits);

    /**
     * @brief Writes the geometry one page's fields state to the row its table selects.
     *
     * @details
     * - ONE APPLY FOR EVERY FIELD: a kind, a dimension, a file and a placement are the same question - what geometry
     *   does this row state - so every commit runs this one function, which asks the page what moved and writes only
     *   when something did (`G1`, `G3`).
     * - IT WRITES THE ROW'S OWN SHAPE WHEN THE SOURCE DID NOT MOVE: a placement edit of a mesh, a BREP or a point cloud
     *   needs no file and no rebuild, because the stored shape is already in hand (`2.36`, `N17`).
     * - A FILE SOURCE TRAVELS AS THE COMMAND: reading a mesh on the application thread would freeze the product, so the
     *   one edit that reads a file is dispatched through `set_visual` / `set_collision`, which owns the worker read
     *   (`2.37`).
     * - A REFUSAL IS STATED ONCE AND THE FIELDS GO BACK TO THE DEFINITION: the document answers the kit's sentence and
     *   `report()` shows it, so a field never stands for a value the definition does not hold (`2.13`, `G11`).
     *
     * @param fields The page whose row is written.
     * @return true when the document installed a change.
     */
    bool applyGeometry(GeometryPage& fields);

    /**
     * @brief Dispatches the one geometry command left, with the geometry a page states.
     *
     * @details
     * - THE ROW THE CHOSEN KIND READS IS STATED, NOT BOTH: a primitive reads `size` and a mesh reads `input`, and the
     *   declaration cannot express that choice, so the panel states the one the row reads (`G4`).
     * - IT IS DISPATCHED DETACHED: the command reads the file on a worker, and waiting on the application thread would
     *   deadlock the main-thread hop.
     *
     * @param fields The page whose row is replaced.
     * @param row    The row to replace.
     * @return true when a call was dispatched; false when nothing could name an owner or a source.
     */
    bool dispatchGeometry(const GeometryPage& fields, int row);

    /**
     * @brief Removes the row one page's table has selected, through that page's slot verb.
     *
     * @param slot Which page removes the row.
     * @return true when the document removed the row.
     */
    bool removeGeometry(GeometryPage::Slot slot);

    /**
     * @brief Whether one page's verbs may write the link they show right now.
     *
     * @details
     * - One answer for the verbs that ask it (add, remove, apply, assign): a current document, a link it resolves, and
     *   a document that IS the definition - a scene's device is shown, never written (`C8`, `2.34`).
     *
     * @param slot Which page asks.
     * @return true when the page's verbs may install an edit.
     */
    [[nodiscard]] bool geometryEditable(GeometryPage::Slot slot) const;

    /**
     * @brief The translated caption of one row.
     *
     * @param field The row.
     * @return Its caption.
     */
    static vn::String captionOf(Field field);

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

  private:
    /// The widget tree `LinkInfoPanel.ui` describes: the arrangement is the file's, the words are this class's.
    Ui::LinkInfoPanel* const    ui_;
    /// The Visual page; it exists once the .ui file has built its widgets.
    std::optional<GeometryPage> visual_page_;
    /// The Collision page.
    std::optional<GeometryPage> collision_page_;
    /// The Joint page.
    std::optional<JointPage>    joint_page_;
    /// The Optics page; only a scanner definition offers it.
    std::optional<OpticsPage>   optics_page_;
    /// The fact rows, created once and only rewritten afterwards (`C17`).
    std::array<FactRow, static_cast<std::size_t>(Field::Count)> fields_{};

    /// The subject the facts and the fields currently state; a resolution that differs fills them again (`2.31`).
    Subject subject_;
    /// The name the field was last filled from; a field that differs from it holds a draft.
    QString shown_name_baseline_;
};

} // namespace robotstudio

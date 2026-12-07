#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <QComboBox>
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
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

#include "FactRow.hpp"
#include "JointUnits.hpp"
#include "LinkEditForm.hpp"
#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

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
 * - A REFRESH HAS TWO REASONS AND ONE FORM: `rebuild()` (the document's content changed) restates the facts and moves
 *   the form's baseline, so a draft survives an edit another panel commits; `onViewStateChanged()` (the selection or the
 *   pose moved) restates what moved and never touches the form's fields. The SUBJECT - device, link name, editable - is
 *   resolved on every call and compared, so a different link fills the form while the same link with a new pose does
 *   not (`2.31`, `G3`, `G11`).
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
        tabs->addTab(general, productText(vn::appfw::translate(u8"robotstudio", u8"General")));

        auto* geometry = new QWidget(tabs);
        new QGridLayout(geometry);
        addPage(geometry, { Field::Visuals, Field::Collisions, Field::Materials });
        tabs->addTab(geometry, productText(vn::appfw::translate(u8"robotstudio", u8"Geometry")));

        auto* joint = new QWidget(tabs);
        new QGridLayout(joint);
        addPage(joint, { Field::Joint, Field::Type, Field::Axis, Field::Limits, Field::Value });
        tabs->addTab(joint, productText(vn::appfw::translate(u8"robotstudio", u8"Joint")));

        // The reference builder's Visual tab: one row per visual of the shown link, with the library entry it draws
        // with, and the one edit the Vine model allows there - which entry that is (2.21). The geometry edit the
        // reference also offers (shape class, parameters, path) has no model support yet, so it is not invented.
        auto* visual_page = new QWidget(tabs);
        auto* visual_layout = new QVBoxLayout(visual_page);
        visual_layout->setContentsMargins(8, 8, 8, 8);
        visuals_ = new QTreeWidget(visual_page);
        visuals_->setColumnCount(3);
        visuals_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Visual")),
                                    productText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                    productText(vn::appfw::translate(u8"robotstudio", u8"Material")) });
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
        assign_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply material")), visual_page);
        assign_row->addWidget(assign_);
        visual_layout->addLayout(assign_row);
        tabs->addTab(visual_page, productText(vn::appfw::translate(u8"robotstudio", u8"Visual")));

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

    /// Whether the Joint page is offered for the shown link (a link that hangs on no joint has none).
    bool jointPageVisible() const
    {
        return tabs_->isTabVisible(tabs_->indexOf(joint_page_));
    }

    /// The name the form currently holds; a draft the user has not committed counts.
    QString nameField() const
    {
        return edit_->nameText();
    }

    /**
     * @brief Puts a name into the form without committing it (a case drives the draft a user types).
     *
     * @param name The name to show in the field.
     */
    void putNameText(const QString& name)
    {
        edit_->setNameText(name);
    }

    /**
     * @brief Puts the joint's limits into the form without committing them; `applyJointEdit()` commits.
     *
     * @param lower The lower limit, in the joint's own display unit (degrees or millimetres).
     * @param upper The upper limit, in the joint's own display unit.
     */
    void putJointLimits(double lower, double upper)
    {
        edit_->setLimits(lower, upper);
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
        edit_->setAxis(x, y, z);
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
        refresh(Refresh::Content);
    }

    void onViewStateChanged() override
    {
        // A pose or a selection moved. The facts and the Value row follow, and the form keeps the draft it holds: only a
        // different subject - another link picked - fills it again (`2.31`).
        refresh(Refresh::ViewState);
    }

  private:
    /// Why the panel is refreshing: the document moved, or only the view's state did.
    enum class Refresh {
        /// The document's content changed (this panel's edit, another panel's, or a reload).
        Content,
        /// The selection or the pose moved; the facts follow, the form's fields do not.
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
         * @return true when the form would state the same subject.
         */
        [[nodiscard]] bool operator==(const Subject& other) const
        {
            return shown == other.shown && device == other.device && link_name == other.link_name &&
                   editable == other.editable;
        }
    };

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
            fields_[static_cast<std::size_t>(field)] = addFactRow(page, *grid, row, captionOf(field));
            ++row;
        }
        grid->setRowStretch(row, 1);
    }

    /**
     * @brief Rewrites every row from the document and the view.
     *
     * @details
     * - It never replaces a widget, so both hooks call it (`C17`).
     *
     * @param kind   Whether the document's content moved or only the view's state.
     * @param reseed true to fill the form from the definition even when the subject did not change - the answer after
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
    LinkEditForm*                                                     edit_{ nullptr };
    QTabWidget*                                                       tabs_{ nullptr };
    QWidget*                                                          joint_page_{ nullptr };
    QTreeWidget*                                                      visuals_{ nullptr };
    QComboBox*                                                        material_choice_{ nullptr };
    QPushButton*                                                      assign_{ nullptr };
    std::array<FactRow, static_cast<std::size_t>(Field::Count)> fields_{};

    /// The subject the facts and the form currently state; a resolution that differs fills the form again (`2.31`).
    Subject subject_;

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
        edit_->clear();
        clearVisuals();
        tabs_->setTabVisible(tabs_->indexOf(joint_page_), false);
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
    setField(Field::Visuals, link->body().visuals().size());
    setField(Field::Collisions, link->body().collisions().size());

    QStringList materials;
    for (const vn::robotics::workcell::Visual& visual : link->body().visuals()) {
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

    // A different link fills the form; the same link keeps the draft a view-state refresh must not touch, and a content
    // refresh moves the baseline under it (`2.31`). `reseed` forces the definition's answer after this panel's own edit.
    if (subject_changed || reseed) {
        edit_->setLink(*link, parent_joint, subject.editable, *subject.device);
    }
    else if (kind == Refresh::Content) {
        edit_->rebase(*link, parent_joint, subject.editable, *subject.device);
    }
    refreshVisuals(*subject.device, *link, subject.editable);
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
        refresh(Refresh::Content, true); // an empty name is not a rename; put the shown one back
        return;
    }

    const vn::robotics::workcell::Link* const link = links[index];
    const vn::String new_name = commandText(edit_->nameText());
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
    if (!edit_->jointChanged()) {
        return;
    }
    const vn::robotics::workcell::Joint* const joint = edit_->joint();
    if (joint == nullptr) {
        return;
    }

    const robotstudio::kit::JointSpec spec = edit_->jointValue();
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
    const std::vector<vn::robotics::workcell::Visual>& visuals = link.body().visuals();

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

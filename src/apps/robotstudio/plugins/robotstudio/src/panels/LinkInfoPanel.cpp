#include "LinkInfoPanel.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

#include <QAbstractItemView>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QString>
#include <QStringList>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Point3.hpp>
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
#include <robotstudio/kit/GeometryEdit.hpp>

#include "FactRow.hpp"
#include "FieldValue.hpp"
#include "LinkInfoGeometryPage.hpp"
#include "LinkInfoJointPage.hpp"
#include "JointUnits.hpp"
#include "PanelBase.hpp"
#include "ProductText.hpp"
#include "SceneRenderView.hpp"
#include "ui_LinkInfoPanel.h"

namespace robotstudio
{

LinkInfoPanel::LinkInfoPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
  , ui_(new Ui::LinkInfoPanel)
{
    ui_->setupUi(impl<QWidget>());

    // The table is what grows with the dock; a page's facts and its fields keep their height.
    ui_->panelLayout->setStretchFactor(ui_->Pages, 1);
    ui_->visualTabLayout->setStretchFactor(ui_->VisualTable, 1);
    ui_->collisionTabLayout->setStretchFactor(ui_->CollisionTable, 1);

    // The construction reads as its parts: the three pages, the words, the fact rows, the tables, and the signals that
    // bind each widget to its one action.
    buildPages();
    buildVocabulary();
    buildFactPages();
    buildTables();
    connectActions();

    refresh();
}

LinkInfoPanel::~LinkInfoPanel()
{
    delete ui_;
}

LinkInfoGeometryPage& LinkInfoPanel::page(LinkInfoGeometryPage::Slot slot)
{
    return slot == LinkInfoGeometryPage::Slot::Visual ? *visual_page_ : *collision_page_;
}

const LinkInfoGeometryPage& LinkInfoPanel::page(LinkInfoGeometryPage::Slot slot) const
{
    return slot == LinkInfoGeometryPage::Slot::Visual ? *visual_page_ : *collision_page_;
}

LinkInfoJointPage& LinkInfoPanel::jointPage()
{
    return *joint_page_;
}

const LinkInfoJointPage& LinkInfoPanel::jointPage() const
{
    return *joint_page_;
}

void LinkInfoPanel::buildPages()
{
    visual_page_.emplace(GeometryPage::Slot::Visual, GeometryPage::Widgets{
                                                       .table           = ui_->VisualTable,
                                                       .empty_label     = ui_->VisualEmptyLabel,
                                                       .add             = ui_->AddVisualButton,
                                                       .remove          = ui_->RemoveVisualButton,
                                                       .kind            = ui_->VisualKindCombo,
                                                       .size_x          = ui_->VisualSizeXSpin,
                                                       .size_y          = ui_->VisualSizeYSpin,
                                                       .size_z          = ui_->VisualSizeZSpin,
                                                       .file_label      = ui_->VisualFileLabel,
                                                       .file_row        = ui_->VisualFileRow,
                                                       .file_edit       = ui_->VisualFileEdit,
                                                       .browse          = ui_->VisualBrowseButton,
                                                       .hint            = ui_->VisualHintLabel,
                                                       .placement_group = ui_->VisualPlacementGroup,
                                                       .material        = ui_->MaterialCombo,
                                                     });
    collision_page_.emplace(GeometryPage::Slot::Collision, GeometryPage::Widgets{
                                                             .table           = ui_->CollisionTable,
                                                             .empty_label     = ui_->CollisionEmptyLabel,
                                                             .add             = ui_->AddCollisionButton,
                                                             .remove          = ui_->RemoveCollisionButton,
                                                             .kind            = ui_->CollisionKindCombo,
                                                             .size_x          = ui_->CollisionSizeXSpin,
                                                             .size_y          = ui_->CollisionSizeYSpin,
                                                             .size_z          = ui_->CollisionSizeZSpin,
                                                             .file_label      = ui_->CollisionFileLabel,
                                                             .file_row        = ui_->CollisionFileRow,
                                                             .file_edit       = ui_->CollisionFileEdit,
                                                             .browse          = ui_->CollisionBrowseButton,
                                                             .hint            = ui_->CollisionHintLabel,
                                                             .placement_group = ui_->CollisionPlacementGroup,
                                                             .material        = nullptr,
                                                           });
    joint_page_.emplace(JointPage::Widgets{
      .type_label        = ui_->TypeLabel,
      .type              = ui_->TypeCombo,
      .parent_link_label = ui_->ParentLinkLabel,
      .parent_link       = ui_->ParentLinkCombo,
      .pose_group        = ui_->PoseGroup,
      .axis_x            = ui_->AxisXSpin,
      .axis_y            = ui_->AxisYSpin,
      .axis_z            = ui_->AxisZSpin,
      .lower             = ui_->LowerSpin,
      .upper             = ui_->UpperSpin,
      .velocity          = ui_->VelocitySpin,
      .acceleration      = ui_->AccelerationSpin,
    });
    // The Optics page builds its own widget (the .ui file names the other pages' widgets); a scanner definition is the
    // only subject that offers it (2.46).
    optics_page_.emplace(ui_->Pages);
    optics_page_->on_role_changed = [this](kit::LinkRole role) { applyLinkRole(role); };
    optics_page_->on_edited        = [this]() { applyPinhole(); };
    ui_->Pages->addTab(optics_page_->widget(),
                       productText(vn::appfw::translate(u8"robotstudio", u8"Optics")));
}

void LinkInfoPanel::buildVocabulary()
{
    // Every word goes through `vn::appfw::translate()` with the `robotstudio` context: a literal in the .ui file would
    // be extracted under the form's own context instead, and a word handed to it through a variable would not be
    // extracted at all (`appfw-translation.md`).
    ui_->Pages->setTabText(ui_->Pages->indexOf(ui_->BasicTab),
                           productText(vn::appfw::translate(u8"robotstudio", u8"Basic")));
    ui_->Pages->setTabText(ui_->Pages->indexOf(ui_->JointTab),
                           productText(vn::appfw::translate(u8"robotstudio", u8"Joint")));
    ui_->Pages->setTabText(ui_->Pages->indexOf(ui_->VisualTab),
                           productText(vn::appfw::translate(u8"robotstudio", u8"Visual")));
    ui_->Pages->setTabText(ui_->Pages->indexOf(ui_->CollisionTab),
                           productText(vn::appfw::translate(u8"robotstudio", u8"Collision")));

    ui_->NameLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Name")));

    ui_->PoseGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Pose")));
    ui_->AxisGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Axis")));
    ui_->LimitsGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Limits")));
    ui_->DynamicGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Dynamic limits")));
    // The two fixed identity facts of the page read as choices the definition settled at creation, so they are stated
    // as disabled combos: the caption names the fact, the field says which value it holds.
    ui_->TypeLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Type")));
    ui_->ParentLinkLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Parent link")));
    // The axis letters are symbols, not words: "X" reads the same in every catalogue, so it is not translated.
    ui_->AxisXLabel->setText(QStringLiteral("X"));
    ui_->AxisYLabel->setText(QStringLiteral("Y"));
    ui_->AxisZLabel->setText(QStringLiteral("Z"));
    ui_->LowerLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Lower limit")));
    ui_->UpperLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Upper limit")));
    ui_->VelocityLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Velocity limit")));
    ui_->AccelerationLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Acceleration limit")));

    ui_->MaterialGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Material")));
    ui_->RemoveVisualButton->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Remove visual")));
    ui_->VisualPlacementGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Placement")));
    ui_->VisualGeometryGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Geometry")));
    ui_->VisualKindLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Kind")));
    ui_->VisualSizeLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Size")));
    ui_->VisualFileLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"File")));
    ui_->VisualBrowseButton->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Browse\u2026")));
    ui_->AddVisualButton->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Add visual")));

    ui_->CollisionPlacementGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Placement")));
    ui_->CollisionGeometryGroup->setTitle(productText(vn::appfw::translate(u8"robotstudio", u8"Geometry")));
    ui_->CollisionKindLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Kind")));
    ui_->CollisionSizeLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Size")));
    ui_->CollisionFileLabel->setText(productText(vn::appfw::translate(u8"robotstudio", u8"File")));
    ui_->CollisionBrowseButton->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Browse\u2026")));
    ui_->AddCollisionButton->setText(productText(vn::appfw::translate(u8"robotstudio", u8"Add collision body")));
    ui_->RemoveCollisionButton->setText(
      productText(vn::appfw::translate(u8"robotstudio", u8"Remove collision body")));

    // A sentence that explains a field is muted, not a disabled control.
    for (QLabel* const label : { ui_->VisualHintLabel, ui_->CollisionHintLabel, ui_->EmptyLabel, ui_->ReadOnlyLabel,
                                 ui_->VisualEmptyLabel, ui_->CollisionEmptyLabel }) {
        label->setEnabled(false);
    }
    ui_->ReadOnlyLabel->setContentsMargins(8, 0, 8, 6);
    ui_->EmptyLabel->setContentsMargins(8, 12, 8, 8);
}

void LinkInfoPanel::buildFactPages()
{
    // One fact grid per page; the rows themselves are created once here and only rewritten afterwards (`C17`).
    addPage(ui_->BasicFacts, { Field::Device, Field::BaseFrame, Field::Virtual });
    addPage(ui_->JointFacts, { Field::ParentJoint, Field::Axis, Field::Limits, Field::Value });
    addPage(ui_->VisualFacts, { Field::Visuals, Field::Materials });
    addPage(ui_->CollisionFacts, { Field::Collisions });
}

void LinkInfoPanel::buildTables()
{
    ui_->VisualTable->setColumnCount(3);
    ui_->VisualTable->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Visual")),
                                        productText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                        productText(vn::appfw::translate(u8"robotstudio", u8"Material")) });
    styleTable(ui_->VisualTable);
    ui_->VisualTable->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    ui_->VisualTable->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    ui_->VisualTable->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    ui_->VisualTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    ui_->CollisionTable->setColumnCount(5);
    ui_->CollisionTable->setHeaderLabels({ QStringLiteral("#"),
                                           productText(vn::appfw::translate(u8"robotstudio", u8"Shape")),
                                           productText(vn::appfw::translate(u8"robotstudio", u8"Size (mm)")),
                                           productText(vn::appfw::translate(u8"robotstudio", u8"Offset (mm)")),
                                           productText(vn::appfw::translate(u8"robotstudio", u8"Rotation (°)")) });
    styleTable(ui_->CollisionTable);
    ui_->CollisionTable->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    ui_->CollisionTable->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    ui_->CollisionTable->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    ui_->CollisionTable->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    ui_->CollisionTable->header()->setSectionResizeMode(4, QHeaderView::Stretch);
    ui_->CollisionTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}

void LinkInfoPanel::connectActions()
{
    QObject::connect(ui_->NameEdit, &QLineEdit::editingFinished, ui_->NameEdit, [this]() { commitName(); });

    // A PAGE ASKS, THE PANEL ANSWERS: a field of a page writes the row it states, and only this class holds the
    // document, the owner name and the verbs (`C8`, `2.37`).
    page(GeometryPage::Slot::Visual).on_edited = [this]() { return applyGeometry(page(GeometryPage::Slot::Visual)); };
    page(GeometryPage::Slot::Visual).on_added = [this]() { return appendDefaultGeometry(GeometryPage::Slot::Visual); };
    page(GeometryPage::Slot::Visual).on_removed = [this]() { return removeGeometry(GeometryPage::Slot::Visual); };
    page(GeometryPage::Slot::Collision).on_edited = [this]() {
        return applyGeometry(page(GeometryPage::Slot::Collision));
    };
    page(GeometryPage::Slot::Collision).on_added = [this]() {
        return appendDefaultGeometry(GeometryPage::Slot::Collision);
    };
    page(GeometryPage::Slot::Collision).on_removed = [this]() { return removeGeometry(GeometryPage::Slot::Collision); };

    jointPage().on_edited = [this]() { commitJoint(); };
}

QString LinkInfoPanel::valueText(const char* caption) const
{
    if (const FactRow* row = findFact(fields_, caption); row != nullptr) {
        return factText(*row);
    }
    return jointPage().choiceText(caption);
}

bool LinkInfoPanel::fieldVisible(const char* caption) const
{
    if (const FactRow* row = findFact(fields_, caption); row != nullptr) {
        return factVisible(*row);
    }
    return jointPage().choiceVisible(caption);
}

QString LinkInfoPanel::emptyText() const
{
    return !ui_->EmptyLabel->isHidden() ? ui_->EmptyLabel->text() : QString();
}

void LinkInfoPanel::renameTo(const QString& name)
{
    {
        const QSignalBlocker blocker(ui_->NameEdit);
        ui_->NameEdit->setText(name);
    }
    commitName();
}

QString LinkInfoPanel::nameField() const
{
    return ui_->NameEdit->text().trimmed();
}

void LinkInfoPanel::putNameText(const QString& name)
{
    const QSignalBlocker blocker(ui_->NameEdit);
    ui_->NameEdit->setText(name);
}

void LinkInfoPanel::applyJointEdit()
{
    commitJoint();
}

bool LinkInfoPanel::jointPageVisible() const
{
    return ui_->Pages->isTabVisible(ui_->Pages->indexOf(ui_->JointTab));
}

void LinkInfoPanel::putJointLimits(double lower, double upper)
{
    jointPage().putLimits(lower, upper);
}

void LinkInfoPanel::putJointVelocity(double value)
{
    jointPage().putVelocity(value);
}

void LinkInfoPanel::putJointAcceleration(double value)
{
    jointPage().putAcceleration(value);
}

void LinkInfoPanel::putJointAxis(double x, double y, double z)
{
    jointPage().putAxis(x, y, z);
}

int LinkInfoPanel::visualRowCount() const
{
    return page(GeometryPage::Slot::Visual).rowCount();
}

QString LinkInfoPanel::visualRowText(int row, int column) const
{
    const QTreeWidgetItem* item = ui_->VisualTable->topLevelItem(row);
    return item != nullptr && column >= 0 && column < ui_->VisualTable->columnCount() ? item->text(column) : QString();
}

void LinkInfoPanel::selectVisualRow(int row)
{
    page(GeometryPage::Slot::Visual).select(row);
}

void LinkInfoPanel::setVisualMaterialChoice(const QString& name)
{
    page(GeometryPage::Slot::Visual).setMaterialChoice(name);
}

QString LinkInfoPanel::visualMaterialChoice() const
{
    return page(GeometryPage::Slot::Visual).materialChoice();
}

bool LinkInfoPanel::visualEditable() const
{
    return page(GeometryPage::Slot::Visual).isEditable();
}

bool LinkInfoPanel::applyVisualMaterial()
{
    GeometryPage& fields = page(GeometryPage::Slot::Visual);
    const int     row    = fields.selectedRow();
    const QString material = fields.materialChoice();
    if (!geometryEditable(GeometryPage::Slot::Visual) || row < 0 || material.isEmpty()) {
        return false;
    }
    // The material library has no document verb (a scene's objects are not its definition), so this edit keeps
    // travelling as its command - which is synchronous, so the page still gets its answer at once (`2.37`).
    return runEdit(u8"assign_visual_material",
                   vn::appfw::CommandArguments::fromValues(
                     { { u8"visual", vn::appfw::CommandValue(row) },
                       { u8"material", vn::appfw::CommandValue(commandText(material)) },
                       { u8"link", vn::appfw::CommandValue(subject_.link_name) } }));
}

bool LinkInfoPanel::addVisual()
{
    return appendDefaultGeometry(GeometryPage::Slot::Visual);
}

bool LinkInfoPanel::addCollision()
{
    return appendDefaultGeometry(GeometryPage::Slot::Collision);
}

bool LinkInfoPanel::appendDefaultGeometry(GeometryPage::Slot slot)
{
    RoboticsDocument* const document = this->document();
    if (!geometryEditable(slot) || robotstudio::kit::geometryTypes().empty()) {
        return false;
    }

    // The list is the subject and the fields edit its row, so Add appends what a fresh body is - the table's first
    // kind at the product's default size - and selects it; every field then edits that row (`2.34`, `G3`).
    const robotstudio::kit::ShapeBuildResult built = robotstudio::kit::buildShape(GeometryPage::defaultSource());
    if (!built) {
        report(built.reason);
        return false;
    }

    // The install appends the row, so naming its index before the edit lets the refresh select what was created.
    page(slot).keepRow(page(slot).rowCount());
    const kit::EditResult result =
      slot == GeometryPage::Slot::Visual
        ? document->addVisual(subject_.link_name, built.shape, robotstudio::kit::GeometryPlacement{})
        : document->addCollision(subject_.link_name, built.shape, robotstudio::kit::GeometryPlacement{});
    if (!result.ok) {
        report(result.reason);
        return false;
    }
    return result.changed;
}

bool LinkInfoPanel::removeSelectedVisual()
{
    return removeGeometry(GeometryPage::Slot::Visual);
}

bool LinkInfoPanel::removeSelectedCollision()
{
    return removeGeometry(GeometryPage::Slot::Collision);
}

bool LinkInfoPanel::removeGeometry(GeometryPage::Slot slot)
{
    RoboticsDocument* const document = this->document();
    GeometryPage&           fields   = page(slot);
    const int               row      = fields.selectedRow();
    if (!geometryEditable(slot) || row < 0) {
        return false;
    }

    // The row that moves into this one's place is what the user wants next, so the refresh selects this index.
    fields.keepRow(row);
    const std::size_t     index  = static_cast<std::size_t>(row);
    const kit::EditResult result = slot == GeometryPage::Slot::Visual
      ? document->removeVisual(subject_.link_name, index)
      : document->removeCollision(subject_.link_name, index);
    if (!result.ok) {
        report(result.reason);
        return false;
    }
    return result.changed;
}

void LinkInfoPanel::applyVisualKind(const vn::String& token)
{
    GeometryPage& fields = page(GeometryPage::Slot::Visual);
    fields.putKind(token);
    applyGeometry(fields);
}

void LinkInfoPanel::applyVisualFile(const vn::String& file)
{
    GeometryPage& fields = page(GeometryPage::Slot::Visual);
    fields.putFile(file);
    applyGeometry(fields);
}

void LinkInfoPanel::applyVisualSize(double x, double y, double z)
{
    GeometryPage& fields = page(GeometryPage::Slot::Visual);
    fields.putSize(x, y, z);
    applyGeometry(fields);
}

void LinkInfoPanel::applyVisualPose(double ox, double oy, double oz, double rx, double ry, double rz)
{
    GeometryPage& fields = page(GeometryPage::Slot::Visual);
    fields.putPlacement({ ox, oy, oz }, { rx, ry, rz });
    applyGeometry(fields);
}

void LinkInfoPanel::applyCollisionKind(const vn::String& token)
{
    GeometryPage& fields = page(GeometryPage::Slot::Collision);
    fields.putKind(token);
    applyGeometry(fields);
}

void LinkInfoPanel::applyCollisionFile(const vn::String& file)
{
    GeometryPage& fields = page(GeometryPage::Slot::Collision);
    fields.putFile(file);
    applyGeometry(fields);
}

void LinkInfoPanel::applyCollisionSize(double x, double y, double z)
{
    GeometryPage& fields = page(GeometryPage::Slot::Collision);
    fields.putSize(x, y, z);
    applyGeometry(fields);
}

void LinkInfoPanel::applyCollisionPose(double ox, double oy, double oz, double rx, double ry, double rz)
{
    GeometryPage& fields = page(GeometryPage::Slot::Collision);
    fields.putPlacement({ ox, oy, oz }, { rx, ry, rz });
    applyGeometry(fields);
}

int LinkInfoPanel::collisionRowCount() const
{
    return page(GeometryPage::Slot::Collision).rowCount();
}

QString LinkInfoPanel::collisionRowText(int row, int column) const
{
    const QTreeWidgetItem* item = ui_->CollisionTable->topLevelItem(row);
    return item != nullptr && column >= 0 && column < ui_->CollisionTable->columnCount() ? item->text(column)
                                                                                         : QString();
}

void LinkInfoPanel::selectCollisionRow(int row)
{
    page(GeometryPage::Slot::Collision).select(row);
}

bool LinkInfoPanel::collisionEditable() const
{
    return page(GeometryPage::Slot::Collision).isEditable();
}

bool LinkInfoPanel::applyGeometry(GeometryPage& fields)
{
    RoboticsDocument* const document = this->document();
    const int               row      = fields.selectedRow();
    if (!geometryEditable(fields.slot()) || row < 0) {
        return false;
    }
    const std::optional<GeometryPage::SlotGeometry> slot = fields.geometry();
    if (!slot) {
        return false;
    }

    const GeometryPage::Delta delta = fields.delta(*slot);
    if (!delta.any()) {
        return false;
    }

    // A FILE SOURCE IS READ ON A WORKER: that one edit keeps travelling as the command that owns the read, and the
    // install that follows re-states these fields through `changed` (`2.37`, `G10`).
    if (delta.shapeChanged() && fields.statesFile()) {
        return dispatchGeometry(fields, row);
    }

    // EVERY OTHER EDIT KEEPS THE ROW'S OWN SHAPE when its source did not move, so a placement of a mesh, a BREP or a
    // point cloud is editable without its file and without a rebuild (`2.36`, `N17`).
    vn::intrusive_ptr<vn::models::Shape> shape = slot->shape;
    if (delta.shapeChanged()) {
        const robotstudio::kit::ShapeBuildResult built = robotstudio::kit::buildShape(fields.source());
        if (!built) {
            report(built.reason);
            fields.stateFields();
            return false;
        }
        shape = built.shape;
    }

    const std::size_t                         index     = static_cast<std::size_t>(row);
    const robotstudio::kit::GeometryPlacement placement = fields.placement();
    const kit::EditResult                     result    = fields.slot() == GeometryPage::Slot::Visual
      ? document->setVisual(subject_.link_name, index, shape, placement)
      : document->setCollision(subject_.link_name, index, shape, placement);
    if (!result.ok) {
        report(result.reason);
        fields.stateFields();
        return false;
    }
    return result.changed;
}

bool LinkInfoPanel::dispatchGeometry(const GeometryPage& fields, int row)
{
    const robotstudio::kit::GeometrySource source = fields.source();
    const robotstudio::kit::GeometryTypeInfo* const type = robotstudio::kit::geometryTypeOf(source.type);
    if (subject_.link_name.empty() || type == nullptr) {
        return false;
    }

    // The list is composed at run time because the declaration cannot express "size for a primitive, file for a mesh"
    // (`G4`): the row is stated first, then the one source field the row reads, then the placement.
    std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
    const auto state = [&values](const char8_t* name, const auto& value) {
        values.emplace_back(vn::String(name), vn::appfw::CommandValue(value));
    };
    state(fields.slot() == GeometryPage::Slot::Visual ? u8"visual" : u8"collision", row);
    state(u8"shape", type->token);
    if (type->file_extensions.empty()) {
        state(u8"size", pointOf(source.size_mm));
    }
    else {
        state(u8"input", source.file);
    }
    const robotstudio::kit::GeometryPlacement placement = fields.placement();
    state(u8"offset", pointOf(placement.offset_mm));
    state(u8"rotation", pointOf(placement.rotation_deg));
    state(u8"owner", subject_.link_name);

    runCommandDetached(fields.slot() == GeometryPage::Slot::Visual ? u8"set_visual" : u8"set_collision",
                       vn::appfw::CommandArguments::fromValues(std::move(values)));
    return true;
}

bool LinkInfoPanel::geometryEditable(GeometryPage::Slot slot) const
{
    return document() != nullptr && !subject_.link_name.empty() && page(slot).isEditable();
}

void LinkInfoPanel::rebuild()
{
    refresh(Refresh::Content);
}

void LinkInfoPanel::onViewStateChanged()
{
    // A pose or a selection moved. The facts and the Current value row follow, and the fields keep the drafts they hold:
    // only a different subject - another link picked - fills them again (`2.31`).
    refresh(Refresh::ViewState);
}

void LinkInfoPanel::addPage(QWidget* page_widget, std::initializer_list<Field> fields)
{
    auto* grid = static_cast<QGridLayout*>(page_widget->layout());
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(6);
    // The captions keep their own width and the values take the rest, so one page's facts read as two columns at the
    // page's edge instead of drifting apart with the dock's width.
    grid->setColumnStretch(0, 0);
    grid->setColumnStretch(1, 1);

    int row = 0;
    for (const Field field : fields) {
        fields_[static_cast<std::size_t>(field)] = addFactRow(page_widget, *grid, row, captionOf(field));
        ++row;
    }
}

void LinkInfoPanel::styleTable(QTreeWidget* table)
{
    table->setRootIsDecorated(false);
    table->setUniformRowHeights(true);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setFrameShape(QFrame::NoFrame);
}

vn::String LinkInfoPanel::captionOf(Field field)
{
    switch (field) {
        case Field::Device:
            return vn::appfw::translate(u8"robotstudio", u8"Device");
        case Field::BaseFrame:
            return vn::appfw::translate(u8"robotstudio", u8"Base frame");
        case Field::Virtual:
            return vn::appfw::translate(u8"robotstudio", u8"Virtual");
        case Field::ParentJoint:
            return vn::appfw::translate(u8"robotstudio", u8"Parent joint");
        case Field::Axis:
            return vn::appfw::translate(u8"robotstudio", u8"Axis");
        case Field::Limits:
            return vn::appfw::translate(u8"robotstudio", u8"Limits");
        case Field::Value:
            return vn::appfw::translate(u8"robotstudio", u8"Current value");
        case Field::Visuals:
            return vn::appfw::translate(u8"robotstudio", u8"Visuals");
        case Field::Materials:
            return vn::appfw::translate(u8"robotstudio", u8"Materials");
        case Field::Collisions:
            return vn::appfw::translate(u8"robotstudio", u8"Collisions");
        case Field::Count:
        default:
            return {};
    }
}

QString LinkInfoPanel::axisText(const vn::robotics::workcell::Joint& joint)
{
    QStringList parts;
    for (const vn::robotics::kinematics::DofInfo& dof : joint.dofInfos()) {
        parts << QStringLiteral("(%1, %2, %3)")
                   .arg(briefNumber(dof.axis.x), briefNumber(dof.axis.y), briefNumber(dof.axis.z));
    }
    return parts.join(QStringLiteral(" · "));
}

QString LinkInfoPanel::limitsText(const vn::robotics::workcell::Joint& joint)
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

QString LinkInfoPanel::valueText(const vn::robotics::workcell::Joint& joint,
                                 const vn::robotics::kinematics::State* state)
{
    if (state == nullptr) {
        return {};
    }
    const vn::robotics::kinematics::Q q = state->qstate(&joint).getQ(&joint);
    QStringList                     parts;
    for (std::size_t index = 0; index < q.size(); ++index) {
        const vn::robotics::kinematics::DofType type = index < joint.dofInfos().size()
                                                         ? joint.dofInfos()[index].type
                                                         : vn::robotics::kinematics::DofType::RevoluteJoint;
        parts << jointUnits(type).text(q[index]);
    }
    return parts.join(QStringLiteral(" · "));
}

void LinkInfoPanel::refresh(Refresh kind, bool reseed)
{
    hideAll();

    RoboticsDocument* document        = this->document();
    const Subject     subject         = resolveSubject();
    const bool        subject_changed = !(subject == subject_);
    subject_                          = subject;

    if (!subject.shown) {
        showNothing(document);
        return;
    }

    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = subject.device->links();
    const vn::robotics::workcell::Link&                          link  = *links[subject.link_index];
    const vn::robotics::workcell::Joint* const parent_joint = kit::carrierJoint(*subject.device, link);

    showPages(subject, parent_joint);
    stateFacts(*document, subject, link, parent_joint);
    stateFields(kind, reseed, subject_changed, link, parent_joint, *subject.device, subject.editable);

    page(GeometryPage::Slot::Visual).state(*subject.device, link, subject.editable);
    page(GeometryPage::Slot::Collision).state(*subject.device, link, subject.editable);
    optics_page_->state(*subject.device, link, subject.editable);
}

void LinkInfoPanel::showNothing(RoboticsDocument* document)
{
    {
        const QSignalBlocker blocker(ui_->NameEdit);
        ui_->NameEdit->clear();
    }
    shown_name_baseline_.clear();
    ui_->NameEdit->setEnabled(false);
    jointPage().clear();
    page(GeometryPage::Slot::Visual).clear();
    page(GeometryPage::Slot::Collision).clear();
    optics_page_->clear();

    ui_->Pages->hide();
    ui_->ReadOnlyLabel->hide();
    ui_->EmptyLabel->setText(productText(document == nullptr
                                           ? vn::appfw::translate(u8"robotstudio", u8"— (no current document)")
                                           : vn::appfw::translate(u8"robotstudio", u8"— (nothing selected)")));
    ui_->EmptyLabel->show();
}

void LinkInfoPanel::showPages(const Subject& subject, const vn::robotics::workcell::Joint* parent_joint)
{
    // The Joint page states a joint; the base link hangs on none, so its page is hidden rather than left blank (`2.31`).
    ui_->Pages->show();
    ui_->EmptyLabel->hide();
    ui_->Pages->setTabVisible(ui_->Pages->indexOf(ui_->JointTab), parent_joint != nullptr);

    // The Optics page states what a SCANNER link is; no other definition carries a camera or a projector (2.46).
    ui_->Pages->setTabVisible(ui_->Pages->indexOf(optics_page_->widget()), kit::isScanner(*subject.device));

    // A scene instance is read-only; the sentence says why once, below the pages, instead of leaving the user to guess
    // from disabled fields.
    ui_->ReadOnlyLabel->setText(
      productText(vn::appfw::translate(u8"robotstudio", u8"Read-only: a scene shows a device its definition owns.")));
    ui_->ReadOnlyLabel->setVisible(!subject.editable);
}

void LinkInfoPanel::stateFacts(const RoboticsDocument& document, const Subject& subject,
                               const vn::robotics::workcell::Link& link,
                               const vn::robotics::workcell::Joint* parent_joint)
{
    setField(Field::Device, subject.device->name());
    if (link.baseFrame() != nullptr && !link.baseFrame()->name().empty()) {
        setField(Field::BaseFrame, link.baseFrame()->name());
    }

    const vn::String yes = vn::appfw::translate(u8"robotstudio", u8"Yes");
    const vn::String no  = vn::appfw::translate(u8"robotstudio", u8"No");
    setField(Field::Virtual, productText(link.isVirtual() ? yes : no));
    setField(Field::Visuals, link.visuals().size());
    setField(Field::Collisions, link.collisions().size());

    QStringList materials;
    for (const vn::robotics::workcell::Visual& visual : link.visuals()) {
        const QString name = productText(visual.materialName());
        if (!name.isEmpty() && !materials.contains(name)) {
            materials.append(name);
        }
    }
    if (!materials.isEmpty()) {
        setField(Field::Materials, materials.join(QStringLiteral(", ")));
    }

    // The joint that carries the link states its two fixed identity facts beside these: they are facts, so they follow
    // every refresh, while the joint's fields follow the draft rule of `stateFields()`.
    jointPage().stateChoices(*subject.device, parent_joint);

    // A joint with no degree of freedom (a flange) has no axis, no range and no value: those rows stay hidden rather
    // than showing an empty fact, and the base link hangs on no joint at all.
    if (parent_joint == nullptr) {
        return;
    }
    setField(Field::ParentJoint, parent_joint->name());
    if (const QString axis = axisText(*parent_joint); !axis.isEmpty()) {
        setField(Field::Axis, axis);
    }
    if (const QString limits = limitsText(*parent_joint); !limits.isEmpty()) {
        setField(Field::Limits, limits);
    }
    if (const QString value = valueText(*parent_joint, &document.state()); !value.isEmpty()) {
        setField(Field::Value, value);
    }
}

void LinkInfoPanel::stateFields(Refresh kind, bool reseed, bool subject_changed,
                                const vn::robotics::workcell::Link&       link,
                                const vn::robotics::workcell::Joint*      parent_joint,
                                const vn::robotics::workcell::Device&     device, bool editable)
{
    // A DIFFERENT LINK FILLS THE FIELDS; THE SAME LINK KEEPS ITS DRAFTS. A view-state refresh never touches a field,
    // and a content refresh moves the baselines under a draft so an edit another panel commits does not throw away what
    // is being typed; `reseed` forces the definition's answer after this panel's own edit (`2.31`, `P14`).
    if (subject_changed || reseed) {
        applyNameBaseline(link, false);
        jointPage().stateFields(parent_joint, editable, false);
    }
    else if (kind == Refresh::Content) {
        applyNameBaseline(link, true);
        jointPage().stateFields(parent_joint, editable, true);
    }
    ui_->NameEdit->setEnabled(editable);
}

LinkInfoPanel::Subject LinkInfoPanel::resolveSubject()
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
    const std::uint32_t                                          index = builderLink(*device);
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

void LinkInfoPanel::applyNameBaseline(const vn::robotics::workcell::Link& link, bool keep_edits)
{
    const QString shown = productText(link.name());
    const bool    keep  = keep_edits && ui_->NameEdit->text().trimmed() != shown_name_baseline_;
    if (!keep) {
        const QSignalBlocker blocker(ui_->NameEdit);
        ui_->NameEdit->setText(shown);
    }
    shown_name_baseline_ = shown;
}

bool LinkInfoPanel::opticsPageVisible() const
{
    return ui_->Pages->isTabVisible(ui_->Pages->indexOf(optics_page_->widget()));
}

int LinkInfoPanel::opticsRoleIndex() const
{
    return optics_page_->roleIndex();
}

int LinkInfoPanel::opticsRoleCount() const
{
    return optics_page_->roleCount();
}

void LinkInfoPanel::selectOpticsRole(int index)
{
    optics_page_->selectRole(index);
}

bool LinkInfoPanel::opticsNumbersEnabled() const
{
    return optics_page_->numbersEnabled();
}

double LinkInfoPanel::opticsNumber(int index) const
{
    return optics_page_->number(index);
}

void LinkInfoPanel::putOpticsNumber(int index, double value)
{
    optics_page_->putNumber(index, value);
}

void LinkInfoPanel::applyLinkRole(kit::LinkRole role)
{
    RoboticsDocument* const document = this->document();
    if (document == nullptr || !subject_.shown) {
        return;
    }
    const kit::EditResult result = document->setLinkRole(subject_.link_name, role);
    if (!result.ok) {
        report(result.reason);
        // The installation announces `changed`, which rebuilds this panel; a refusal announces nothing, so the page
        // is restated here to put the definition's role back under the choice.
        refresh(Refresh::Content);
    }
}

void LinkInfoPanel::applyPinhole()
{
    RoboticsDocument* const document = this->document();
    if (document == nullptr || !subject_.shown || !optics_page_->numbersEnabled()) {
        return;
    }
    const kit::EditResult result = document->setPinhole(subject_.link_name, optics_page_->spec());
    if (!result.ok) {
        report(result.reason);
        refresh(Refresh::Content);
    }
}

void LinkInfoPanel::commitName()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t                                          index = builderLink(*device);
    if (index == kNoLink || index >= links.size() || links[index] == nullptr) {
        return;
    }

    const QString typed = ui_->NameEdit->text().trimmed();
    if (typed == shown_name_baseline_) {
        return; // nothing was typed since the field was filled
    }
    if (typed.isEmpty()) {
        refresh(Refresh::Content, true); // an empty name is not a rename; put the shown one back
        return;
    }

    const vn::robotics::workcell::Link* const link      = links[index];
    const vn::appfw::CommandArguments         arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(link->name()) },
        { vn::String(u8"name"), vn::appfw::CommandValue(commandText(typed)) } });
    if (!runEdit(u8"rename_link", arguments)) {
        refresh(Refresh::Content, true); // the definition still holds the old name, so the field must show it
    }
}

void LinkInfoPanel::commitJoint()
{
    JointPage& page = jointPage();
    const vn::robotics::workcell::Joint* const joint = page.joint();
    if (!page.isEditable() || joint == nullptr) {
        return;
    }
    const JointPage::Delta changed = page.delta();
    if (!changed.any()) {
        return;
    }

    const robotstudio::kit::JointSpec spec = page.spec();

    // ONLY THE GROUPS A USER CHANGED ARE STATED: a field left untouched is omitted, so `set_joint` keeps the joint's
    // current value for it instead of re-stating a value the field only displays rounded (`2.31`, `G10`). A fixed joint
    // has no degree of freedom, so its axis and limits are never stated (the command would refuse them).
    const bool movable = !joint->dofInfos().empty();
    std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
    const auto state = [&values](const char8_t* name, const auto& value) {
        values.emplace_back(vn::String(name), vn::appfw::CommandValue(value));
    };
    state(u8"joint", joint->name());
    if (movable && changed.axis) {
        state(u8"axis", pointOf(spec.axis));
    }
    if (changed.offset) {
        state(u8"offset", pointOf(spec.offset));
    }
    if (changed.rotation) {
        state(u8"rotation", pointOf(spec.rotation));
    }
    if (movable && changed.lower) {
        state(u8"lower", spec.lower);
    }
    if (movable && changed.upper) {
        state(u8"upper", spec.upper);
    }
    if (movable && changed.velocity) {
        state(u8"velocity", spec.velocity_limit);
    }
    if (movable && changed.acceleration) {
        state(u8"acceleration", spec.acceleration_limit);
    }

    if (!runEdit(u8"set_joint", vn::appfw::CommandArguments::fromValues(std::move(values)))) {
        refresh(Refresh::Content, true); // the definition still holds the old values
        return;
    }

    // The install answered the kit's own normalization (a unit axis, limits in order): the fields state the definition,
    // not the draft that was just spent.
    refresh(Refresh::Content, true);
}

} // namespace robotstudio

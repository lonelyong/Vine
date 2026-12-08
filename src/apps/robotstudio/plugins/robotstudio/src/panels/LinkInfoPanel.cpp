#include "LinkInfoPanel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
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
#include <vine/appfw/CommandArguments.hpp>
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
#include <robotstudio/kit/GeometryEdit.hpp>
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

LinkInfoPanel::LinkInfoPanel(QWidget* parent)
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

    // Collision: the link's collision geometries and the form that appends one (`2.33`, `2.34`). The page is named for
    // the slot it shows; the editor is the same `GeometryEditForm` the Visual page uses.
    auto* collision_page  = new QWidget(tabs);
    auto* collision_col   = new QVBoxLayout(collision_page);
    collision_col->setContentsMargins(8, 8, 8, 8);
    collision_col->setSpacing(6);
    auto* collision_facts = new QWidget(collision_page);
    new QGridLayout(collision_facts);
    addPage(collision_facts, { Field::Collisions });
    collision_col->addWidget(collision_facts);

    collision_col->addWidget(
      makeSectionLabel(vn::appfw::translate(u8"robotstudio", u8"Collision bodies"), collision_page));
    collision_empty_ = makeEmptyLabel(collision_page);
    collision_col->addWidget(collision_empty_);

    // The verbs sit above the table they act on, so a box that grows with the dock never separates a control from
    // its subject (`2.34`).
    collision_form_ = new GeometryEditForm(collision_page);
    collision_form_->setAddText(vn::appfw::translate(u8"robotstudio", u8"Add collision body"));
    collision_col->addWidget(collision_form_);

    remove_collision_ = new QPushButton(
      productText(vn::appfw::translate(u8"robotstudio", u8"Remove collision body")), collision_page);
    replace_collision_ = new QPushButton(
      productText(vn::appfw::translate(u8"robotstudio", u8"Replace collision body")), collision_page);
    auto* remove_row = new QHBoxLayout();
    remove_row->addStretch(1);
    remove_row->addWidget(replace_collision_);
    remove_row->addWidget(remove_collision_);
    collision_col->addLayout(remove_row);

    collisions_ = new QTreeWidget(collision_page);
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
    collision_col->addWidget(collisions_, 1);
    tabs->addTab(collision_page, productText(vn::appfw::translate(u8"robotstudio", u8"Collision")));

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

    // Visual: the link's visual geometries, the library entry each draws with, and the same geometry form the
    // Collision page uses (`2.21`, `2.33`).
    auto* visual_page   = new QWidget(tabs);
    auto* visual_layout = new QVBoxLayout(visual_page);
    visual_layout->setContentsMargins(8, 8, 8, 8);
    visual_layout->setSpacing(6);
    auto* visual_facts = new QWidget(visual_page);
    new QGridLayout(visual_facts);
    addPage(visual_facts, { Field::Visuals, Field::Materials });
    visual_layout->addWidget(visual_facts);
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
    visuals_->setMinimumHeight(120);
    visual_layout->addWidget(visuals_, 1);

    visual_form_ = new GeometryEditForm(visual_page);
    visual_form_->setAddText(vn::appfw::translate(u8"robotstudio", u8"Add visual"));
    visual_layout->addWidget(visual_form_);
    remove_visual_ = new QPushButton(
      productText(vn::appfw::translate(u8"robotstudio", u8"Remove visual")), visual_page);
    replace_visual_ = new QPushButton(
      productText(vn::appfw::translate(u8"robotstudio", u8"Replace visual")), visual_page);
    auto* remove_visual_row = new QHBoxLayout();
    remove_visual_row->addStretch(1);
    remove_visual_row->addWidget(replace_visual_);
    remove_visual_row->addWidget(remove_visual_);
    visual_layout->addLayout(remove_visual_row);
    tabs->addTab(visual_page, productText(vn::appfw::translate(u8"robotstudio", u8"Visual")));

    QObject::connect(visuals_, &QTreeWidget::currentItemChanged, visuals_,
                     [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onVisualSelectionChanged(current); });
    QObject::connect(collisions_, &QTreeWidget::currentItemChanged, collisions_,
                     [this](QTreeWidgetItem* current, QTreeWidgetItem*) { onCollisionSelectionChanged(current); });
    QObject::connect(assign_, &QPushButton::clicked, assign_, [this] { applyVisualMaterial(); });
    QObject::connect(remove_visual_, &QPushButton::clicked, remove_visual_, [this] { removeSelectedVisual(); });
    QObject::connect(replace_visual_, &QPushButton::clicked, replace_visual_, [this] { replaceSelectedVisual(); });
    QObject::connect(remove_collision_, &QPushButton::clicked, remove_collision_,
                     [this] { removeSelectedCollision(); });
    QObject::connect(replace_collision_, &QPushButton::clicked, replace_collision_,
                     [this] { replaceSelectedCollision(); });

    identity_->on_rename       = [this]() { commitName(); };
    identity_->on_apply_parent = [this]() { commitParent(); };
    joint_form_->on_apply      = [this]() { commitJoint(); };
    visual_form_->on_add       = [this]() { addVisual(); };
    collision_form_->on_add    = [this]() { addCollision(); };

    root->addWidget(tabs, 1);

    tabs_       = tabs;
    joint_page_ = joint;

    refresh();
}

bool LinkInfoPanel::applyVisualMaterial()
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

bool LinkInfoPanel::addCollision()
{
    if (!collision_editable_ || shown_link_name_.isEmpty()) {
        return false;
    }

    // The geometry is appended, so the new row is the last one; naming it before the edit lets the refresh that follows
    // the install select what was just created.
    selected_collision_ = collisions_->topLevelItemCount();
    return dispatchGeometry(u8"add_collision", collision_form_->spec(), std::nullopt);
}

bool LinkInfoPanel::addVisual()
{
    if (!visual_editable_ || shown_link_name_.isEmpty()) {
        return false;
    }

    selected_visual_ = visuals_->topLevelItemCount();
    return dispatchGeometry(u8"add_visual", visual_form_->spec(), std::nullopt);
}

bool LinkInfoPanel::replaceSelectedCollision()
{
    const vn::robotics::workcell::Link* const link = shownLink();
    const int                                 row  = collisions_->indexOfTopLevelItem(collisions_->currentItem());
    if (!collision_editable_ || link == nullptr || row < 0) {
        return false;
    }

    // A kind this build cannot create cannot be restated either: a BREP or a point cloud has no row in the table, so
    // the form states nothing for it and no replacement could be built (`2.36`, `RS19`).
    const std::size_t                                     index  = static_cast<std::size_t>(row);
    const std::vector<vn::robotics::workcell::Collision>& bodies = link->collisions();
    if (index >= bodies.size() || bodies[index].shape() == nullptr ||
        robotstudio::kit::geometryTypeOfShape(*bodies[index].shape()) == nullptr) {
        return false;
    }

    selected_collision_ = row;
    return dispatchGeometry(u8"set_collision", collision_form_->spec(),
                            std::make_pair(vn::String(u8"collision"), row));
}

bool LinkInfoPanel::replaceSelectedVisual()
{
    const vn::robotics::workcell::Link* const link = shownLink();
    const int                                 row  = visuals_->indexOfTopLevelItem(visuals_->currentItem());
    if (!visual_editable_ || link == nullptr || row < 0) {
        return false;
    }

    const std::size_t                                  index   = static_cast<std::size_t>(row);
    const std::vector<vn::robotics::workcell::Visual>& visuals = link->visuals();
    if (index >= visuals.size() || visuals[index].shape() == nullptr ||
        robotstudio::kit::geometryTypeOfShape(*visuals[index].shape()) == nullptr) {
        return false;
    }

    selected_visual_ = row;
    return dispatchGeometry(u8"set_visual", visual_form_->spec(), std::make_pair(vn::String(u8"visual"), row));
}

bool LinkInfoPanel::dispatchGeometry(const vn::String& command, const robotstudio::kit::GeometrySpec& spec,
                                     const std::optional<std::pair<vn::String, int>>& row)
{
    if (shown_link_name_.isEmpty() || spec.source.type == nullptr) {
        return false;
    }
    const robotstudio::kit::GeometryTypeInfo* const type = robotstudio::kit::geometryTypeOf(spec.source.type);
    if (type == nullptr) {
        return false;
    }

    const vn::appfw::CommandValue owner(commandText(shown_link_name_));
    const vn::appfw::CommandValue offset(
      vn::math::Point3d(spec.placement.offset_mm.x, spec.placement.offset_mm.y, spec.placement.offset_mm.z));
    const vn::appfw::CommandValue rotation(
      vn::math::Point3d(spec.placement.rotation_deg.x, spec.placement.rotation_deg.y, spec.placement.rotation_deg.z));

    // The row is stated first when one is replaced; the list is composed at run time because the declaration cannot
    // express "size for a primitive, file for a mesh" (`G4`).
    std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
    if (row.has_value()) {
        values.emplace_back(row->first, vn::appfw::CommandValue(row->second));
    }
    values.emplace_back(u8"shape", vn::appfw::CommandValue(type->token));
    if (type->file_extensions.empty()) {
        values.emplace_back(u8"size", vn::appfw::CommandValue(vn::math::Point3d(
                                       spec.source.size_mm.x, spec.source.size_mm.y, spec.source.size_mm.z)));
    }
    else {
        values.emplace_back(u8"input", vn::appfw::CommandValue(spec.source.file));
    }
    values.emplace_back(u8"offset", offset);
    values.emplace_back(u8"rotation", rotation);
    values.emplace_back(u8"owner", owner);

    runCommandDetached(command, vn::appfw::CommandArguments::fromValues(std::move(values)));
    return true;
}

bool LinkInfoPanel::removeSelectedVisual()
{
    const int row = visuals_->indexOfTopLevelItem(visuals_->currentItem());
    if (!visual_editable_ || row < 0 || shown_link_name_.isEmpty()) {
        return false;
    }
    selected_visual_ = row;
    return runEdit(u8"remove_visual",
                   vn::appfw::CommandArguments::fromValues(
                     { { u8"visual", vn::appfw::CommandValue(row) },
                       { u8"owner", vn::appfw::CommandValue(commandText(shown_link_name_)) } }));
}

bool LinkInfoPanel::removeSelectedCollision()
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

void LinkInfoPanel::rebuild()
{
    refresh(Refresh::Content);
}

void LinkInfoPanel::onViewStateChanged()
{
    // A pose or a selection moved. The facts and the Value row follow, and the forms keep the drafts they hold: only
    // a different subject - another link picked - fills them again (`2.31`).
    refresh(Refresh::ViewState);
}

void LinkInfoPanel::addPage(QWidget* page, std::initializer_list<Field> fields)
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

QLabel* LinkInfoPanel::makeSectionLabel(const vn::String& caption, QWidget* parent)
{
    auto* label = new QLabel(productText(caption), parent);
    QFont font  = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

QLabel* LinkInfoPanel::makeEmptyLabel(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setWordWrap(true);
    label->setEnabled(false); // muted: an explanation, not a control
    label->hide();
    return label;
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

QString LinkInfoPanel::shapeText(const vn::robotics::workcell::Visual& visual)
{
    return visual.shape() != nullptr ? productText(visual.shape()->name()) : QString();
}

QString LinkInfoPanel::collisionShapeText(const vn::robotics::workcell::Collision& collision)
{
    const vn::intrusive_ptr<vn::models::Shape>& shape = collision.shape();
    if (shape == nullptr) {
        return QStringLiteral("—");
    }

    // A row this build can create is named by its own translated word; a kind the table does not offer (a BREP, a point
    // cloud a package carries) is named by its family, because pretending it is a box would misreport the geometry
    // (`G4`). The token is the stable identity; the words are the surface's.
    if (const robotstudio::kit::GeometryTypeInfo* const row = robotstudio::kit::geometryTypeOfShape(*shape);
        row != nullptr) {
        if (row->token == u8"box") {
            return productText(vn::appfw::translate(u8"robotstudio", u8"Box"));
        }
        if (row->token == u8"cylinder") {
            return productText(vn::appfw::translate(u8"robotstudio", u8"Cylinder"));
        }
        if (row->token == u8"sphere") {
            return productText(vn::appfw::translate(u8"robotstudio", u8"Sphere"));
        }
        if (row->token == u8"mesh") {
            return productText(vn::appfw::translate(u8"robotstudio", u8"Mesh"));
        }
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
        case vn::models::ShapeType::Cone:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Cone"));
        case vn::models::ShapeType::Ellipsoid:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Ellipsoid"));
        default:
            return QStringLiteral("—");
    }
}

QString LinkInfoPanel::collisionSizeText(const vn::robotics::workcell::Collision& collision)
{
    const vn::intrusive_ptr<vn::models::Shape>& shape = collision.shape();
    if (shape == nullptr) {
        return QStringLiteral("—");
    }
    const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*shape);
    if (!size.has_value()) {
        return QStringLiteral("—");
    }

    const robotstudio::kit::GeometryTypeInfo* const row = robotstudio::kit::geometryTypeOfShape(*shape);
    const bool box      = row != nullptr && row->token == u8"box";
    const bool cylinder = row != nullptr && row->token == u8"cylinder";

    const QLocale locale;
    const auto    number = [&locale](double value) { return locale.toString(value, 'g', 4); };
    if (box) {
        return QStringLiteral("%1 × %2 × %3").arg(number(size->x), number(size->y), number(size->z));
    }
    if (cylinder) {
        return QStringLiteral("r %1, h %2").arg(number(size->x), number(size->y));
    }
    return QStringLiteral("r %1").arg(number(size->x));
}

QString LinkInfoPanel::collisionPoseText(const vn::robotics::workcell::Collision& collision, bool rotation)
{
    // THE POSE IS THE BODY'S, NOT THE SHAPE'S: every kind carries a tf, so a mesh or a BREP body states its offset and
    // rotation like a primitive does. Asking a primitive spec would hide the pose of a kind no primitive states (`G4`).
    const robotstudio::kit::GeometryPlacement placement = robotstudio::kit::geometryPlacement(collision.tf());
    const vn::math::Vec3d&              value = rotation ? placement.rotation_deg : placement.offset_mm;

    const QLocale locale;
    const auto    number = [&locale](double component) { return locale.toString(component, 'g', 4); };
    return QStringLiteral("%1, %2, %3").arg(number(value.x), number(value.y), number(value.z));
}

QString LinkInfoPanel::axisText(const vn::robotics::workcell::Joint& joint)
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

QString LinkInfoPanel::valueText(const vn::robotics::workcell::Joint& joint, const vn::robotics::kinematics::State* state)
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

void LinkInfoPanel::refresh(Refresh kind, bool reseed)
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

    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links        = subject.device->links();
    const vn::robotics::workcell::Link* const                     link         = links[subject.link_index];
    const vn::robotics::workcell::Joint*                          parent_joint = kit::carrierJoint(*subject.device, *link);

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
    if (!identity_->nameChanged()) {
        return;
    }
    if (identity_->nameText().isEmpty()) {
        refresh(Refresh::Content, true); // an empty name is not a rename; put the shown one back
        return;
    }

    const vn::robotics::workcell::Link* const link     = links[index];
    const vn::String                          new_name = commandText(identity_->nameText());
    const vn::appfw::CommandArguments         arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"link"), vn::appfw::CommandValue(link->name()) },
        { vn::String(u8"name"), vn::appfw::CommandValue(new_name) } });
    if (!runEdit(u8"rename_link", arguments)) {
        refresh(Refresh::Content, true); // the definition still holds the old name, so the field must show it
    }
}

void LinkInfoPanel::commitParent()
{
    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr || !identity_->parentChanged()) {
        return;
    }
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    const std::uint32_t                                          index = builderLink(*device);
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

void LinkInfoPanel::commitJoint()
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

void LinkInfoPanel::refreshVisuals(const vn::robotics::workcell::Device& device,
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

            // The rows were rebuilt for a link, so the form states the row the table now shows; a pose refresh keeps
            // the draft it holds (`2.31`, `2.37`).
            selected_visual_ = wanted;
            putRowInForm(*visual_form_, link, wanted, true);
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
    visual_empty_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No visuals on this link.")));
    visual_empty_->setVisible(visuals.empty());
    updateAssignState();
}

void LinkInfoPanel::refreshCollisions(const vn::robotics::workcell::Device& device,
                                      const vn::robotics::workcell::Link& link, bool editable)
{
    const std::vector<vn::robotics::workcell::Collision>& collisions = link.collisions();
    const QString                                         link_name  = productText(link.name());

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

            // The rows were rebuilt for a link, so the form states the row the table now shows; a pose refresh keeps
            // the draft it holds (`2.31`, `2.37`).
            selected_collision_ = wanted;
            putRowInForm(*collision_form_, link, wanted, false);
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

    shown_device_          = &device;
    shown_collision_count_ = collisions.size();
    collision_editable_    = editable;
    collision_empty_->setText(
      editable ? productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies yet."))
               : productText(vn::appfw::translate(u8"robotstudio", u8"No collision bodies on this link.")));
    collision_empty_->setVisible(collisions.empty());
    updateCollisionState();
}

void LinkInfoPanel::clearVisuals()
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

void LinkInfoPanel::clearCollisions()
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

void LinkInfoPanel::onVisualSelectionChanged(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        selected_visual_ = visuals_->indexOfTopLevelItem(current);
    }
    if (const vn::robotics::workcell::Link* const link = shownLink(); link != nullptr) {
        putRowInForm(*visual_form_, *link, selected_visual_, true);
    }
    updateAssignState();
}

void LinkInfoPanel::onCollisionSelectionChanged(QTreeWidgetItem* current)
{
    if (current != nullptr) {
        selected_collision_ = collisions_->indexOfTopLevelItem(current);
    }
    if (const vn::robotics::workcell::Link* const link = shownLink(); link != nullptr) {
        putRowInForm(*collision_form_, *link, selected_collision_, false);
    }
    updateCollisionState();
}

const vn::robotics::workcell::Link* LinkInfoPanel::shownLink() const
{
    if (shown_device_ == nullptr || shown_link_name_.isEmpty()) {
        return nullptr;
    }
    for (const vn::raw_ptr<vn::robotics::workcell::Link> link : shown_device_->links()) {
        if (link != nullptr && productText(link->name()) == shown_link_name_) {
            return link;
        }
    }
    return nullptr;
}

void LinkInfoPanel::putRowInForm(GeometryEditForm& form, const vn::robotics::workcell::Link& link, int row, bool visual)
{
    if (row < 0) {
        return;
    }
    const std::size_t index = static_cast<std::size_t>(row);

    const vn::models::Shape* shape = nullptr;
    vn::math::Isometry3d     tf;
    if (visual) {
        if (index >= link.visuals().size()) {
            return;
        }
        shape = link.visuals()[index].shape().get();
        tf    = link.visuals()[index].tf();
    }
    else {
        if (index >= link.collisions().size()) {
            return;
        }
        shape = link.collisions()[index].shape().get();
        tf    = link.collisions()[index].tf();
    }
    if (shape == nullptr) {
        return;
    }

    // A kind this build cannot create has no row in the table, so there is no source to state (`2.36`, `RS19`).
    const robotstudio::kit::GeometryTypeInfo* const type = robotstudio::kit::geometryTypeOfShape(*shape);
    if (type == nullptr) {
        return;
    }

    form.setSource(type->token);
    if (const std::optional<vn::math::Vec3d> size = robotstudio::kit::geometrySize(*shape); size.has_value()) {
        form.setSize(size->x, size->y, size->z);
    }
    // A stored shape does not remember the file it came from, so a mesh row asks for it again (`2.36`).
    form.setFile(vn::String());

    const robotstudio::kit::GeometryPlacement placement = robotstudio::kit::geometryPlacement(tf);
    form.setOffset(placement.offset_mm.x, placement.offset_mm.y, placement.offset_mm.z);
    form.setRotation(placement.rotation_deg.x, placement.rotation_deg.y, placement.rotation_deg.z);
}

void LinkInfoPanel::updateAssignState()
{
    const bool has_choice = material_choice_->count() > 0 && material_choice_->currentIndex() >= 0;
    const bool has_row    = visual_editable_ && visuals_->currentItem() != nullptr;
    material_choice_->setEnabled(visual_editable_ && has_choice);
    assign_->setEnabled(visual_editable_ && has_choice && visuals_->currentItem() != nullptr);
    remove_visual_->setEnabled(has_row);
    replace_visual_->setEnabled(has_row);
    visual_form_->setEditable(visual_editable_);
}

void LinkInfoPanel::updateCollisionState()
{
    const bool has_row = collision_editable_ && collisions_->currentItem() != nullptr;
    remove_collision_->setEnabled(has_row);
    replace_collision_->setEnabled(has_row);
    collision_form_->setEditable(collision_editable_);
}

} // namespace robotstudio

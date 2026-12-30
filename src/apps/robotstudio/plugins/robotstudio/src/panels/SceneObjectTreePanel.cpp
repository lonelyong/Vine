#include "SceneObjectTreePanel.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPoint>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include <robotstudio/kit/Chain.hpp>

#include "PanelBase.hpp"
#include "SceneBuild.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

SceneObjectTreePanel::SceneObjectTreePanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());

    // The tree is a scene's: with no current document, or a device document (one definition, no workcell), the tree has
    // no rows and this line states why instead of leaving an empty dock (`G4`, `G11`).
    message_ = new QLabel(impl<QWidget>());
    message_->setWordWrap(true);
    root->addWidget(message_);

    tree_ = new QTreeWidget(impl<QWidget>());
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Name")),
                             productText(vn::appfw::translate(u8"robotstudio", u8"Kind")) });
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    root->addWidget(tree_, 1);

    // A click selects what the row names; a check box shows or hides the object. Both are the view's state (2.9),
    // so this class only forwards the gesture.
    QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { clickItem(item); });
    QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(tree_, &QTreeWidget::customContextMenuRequested, tree_,
                     [this](const QPoint& position) { showContextMenu(position); });

    rebuild();
}

void SceneObjectTreePanel::onViewStateChanged()
{
    syncSelection();
}

QString SceneObjectTreePanel::objectKindText(const vn::robotics::workcell::SceneObject& object)
{
    // THE KIND SAYS WHAT THE ROW IS, so a kind that gets its own class gets its own word here (`G1`, `G12`): a
    // coordinate would otherwise be listed as a rigid object it has no body for.
    switch (object.kind()) {
        case vn::robotics::workcell::SceneObjectKind::Device:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Device"));
        case vn::robotics::workcell::SceneObjectKind::RigidObject:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Rigid object"));
        case vn::robotics::workcell::SceneObjectKind::Coordinate:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Coordinate"));
    }
    return {};
}

QString SceneObjectTreePanel::rootText(const vn::robotics::kinematics::Frame& root)
{
    const QString name = productText(root.name());
    return name.isEmpty() ? productText(vn::appfw::translate(u8"robotstudio", u8"World")) : name;
}

void SceneObjectTreePanel::showMessage(const vn::String& sentence)
{
    message_->setText(productText(sentence));
    message_->show();
}

void SceneObjectTreePanel::rebuild()
{
    rebuilding_ = true;
    tree_->clear();
    rows_.clear();

    RoboticsDocument* document = this->document();

    // THE TREE IS A SCENE'S: a device document is one definition and owns no workcell, so it has no object tree. The
    // panel states the reason instead of leaving an empty dock that reads as a failed load (`G4`, `G11`).
    if (document == nullptr || document->workcell() == nullptr) {
        showMessage(document == nullptr
                      ? vn::appfw::translate(u8"robotstudio", u8"— (no current document)")
                      : vn::appfw::translate(
                          u8"robotstudio", u8"The object tree belongs to a scene, and a device definition holds no scene objects"));
        rebuilding_ = false;
        syncSelection();
        return;
    }
    message_->hide();

    const SceneRenderView* view   = this->view();
    const SceneSource      source = document->sceneSource();
    if (source.root == nullptr) {
        rebuilding_ = false;
        syncSelection();
        return;
    }

    // THE WORLD IS THE ROOT ROW: every object hangs from the world frame through the frame tree, so this row is the one
    // row every scene has and a top-level object is its child (`G1`, `G3`). It is not a scene object, so it carries no
    // check box and a click on it selects nothing (`G13`).
    QTreeWidgetItem* const world_row =
      addRow(nullptr, rootText(*source.root), productText(vn::appfw::translate(u8"robotstudio", u8"World")), nullptr,
             kNoLink, false, true);
    world_row->setExpanded(true);

    // The nesting is the document's: an object hangs under the object that owns the frame its base frame is mounted on,
    // and an object whose parent is not in the list is a child of the world row - the same root the frame tree has.
    std::unordered_map<const vn::robotics::workcell::SceneObject*, std::size_t> indices;
    indices.reserve(source.objects.size());
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        if (source.objects[index] != nullptr) {
            indices.emplace(source.objects[index], index);
        }
    }
    std::vector<std::vector<std::size_t>> children(source.objects.size());
    std::vector<std::size_t>              roots;
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::robotics::workcell::SceneObject* object = source.objects[index];
        if (object == nullptr) {
            continue;
        }
        const vn::robotics::workcell::SceneObject* parent = object->parentObject();
        const auto found = parent != nullptr && parent != object ? indices.find(parent) : indices.end();
        if (found != indices.end()) {
            children[found->second].push_back(index);
        }
        else {
            roots.push_back(index);
        }
    }

    for (const std::size_t root : roots) {
        addObjectRow(world_row, source, view, root, children);
    }

    rebuilding_ = false;
    syncSelection();
}

void SceneObjectTreePanel::addObjectRow(QTreeWidgetItem* parent, const SceneSource& source,
                                        const SceneRenderView* view, std::size_t index,
                                        const std::vector<std::vector<std::size_t>>& children)
{
    const vn::robotics::workcell::SceneObject* object = source.objects[index];
    if (object == nullptr) {
        return;
    }
    QTreeWidgetItem* item =
      addRow(parent, productText(object->name()), objectKindText(*object), object, kNoLink, true,
             view == nullptr || view->isObjectVisible(object));

    if (const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object)) {
        addChainRows(item, object, *device);
    }
    for (const std::size_t child : children[index]) {
        addObjectRow(item, source, view, child, children);
    }
}

void SceneObjectTreePanel::addChainRows(QTreeWidgetItem* parent,
                                        vn::rptr<const vn::robotics::workcell::SceneObject> object,
                                        const vn::robotics::workcell::Device& device)
{
    const std::vector<vn::rptr<vn::robotics::workcell::Link>> links = device.links();
    std::vector<QTreeWidgetItem*> link_rows(links.size(), nullptr);
    for (const kit::ChainLink& node : kit::deviceChain(device)) {
        if (node.link_index >= links.size() || links[node.link_index] == nullptr) {
            continue;
        }
        QTreeWidgetItem* const parent_row =
          node.parent_index.has_value() && *node.parent_index < link_rows.size() ? link_rows[*node.parent_index] : parent;
        // A joint is not an object: clicking its row selects the device it belongs to, which is what the picture can
        // highlight (2.9).
        QTreeWidgetItem* const joint_row =
          node.joint != nullptr
            ? addRow(parent_row, productText(node.joint->name()), jointKindText(*node.joint), object, kNoLink, false, true)
            : nullptr;
        link_rows[node.link_index] =
          addRow(joint_row != nullptr ? joint_row : parent_row, productText(links[node.link_index]->name()),
                 productText(vn::appfw::translate(u8"robotstudio", u8"Link")), object, node.link_index, false, true);
    }
}

QTreeWidgetItem* SceneObjectTreePanel::addRow(QTreeWidgetItem* parent, const QString& text, const QString& kind,
                                              vn::rptr<const vn::robotics::workcell::SceneObject> object,
                                              std::uint32_t link, bool checkable, bool checked)
{
    auto* item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
    item->setText(0, text);
    item->setText(1, kind);
    if (checkable) {
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
    }

    const int row = static_cast<int>(rows_.size());
    rows_.push_back(RowInfo{ .item = item, .object = object, .link = link });
    item->setData(0, Qt::UserRole, row); // the row record is what a click and a sync look up
    return item;
}

void SceneObjectTreePanel::syncSelection()
{
    tree_->clearSelection();

    const SceneRenderView* view   = this->view();
    const auto             object = view != nullptr ? view->selectedObject() : nullptr;
    if (object != nullptr) {
        const std::uint32_t link       = view->selectedLink();
        QTreeWidgetItem*    chosen     = nullptr;
        QTreeWidgetItem*    object_row = nullptr;
        for (const RowInfo& row : rows_) {
            if (row.object != object) {
                continue;
            }
            if (row.link == link) {
                chosen = row.item;
                break;
            }
            if (row.link == kNoLink) {
                object_row = row.item;
            }
        }
        if (chosen == nullptr) {
            chosen = object_row; // a picked leaf whose link is not listed still selects the object
        }
        if (chosen != nullptr) {
            chosen->setSelected(true);
            tree_->scrollToItem(chosen);
        }
    }
}

void SceneObjectTreePanel::clickItem(QTreeWidgetItem* item)
{
    if (rebuilding_) {
        return;
    }
    const RowInfo*   row  = rowOf(item);
    SceneRenderView* view = this->view();
    if (row == nullptr || view == nullptr || row->object == nullptr) {
        return;
    }
    // The view owns the selection; the row only names what to select: a link row names its link, a device/object or
    // joint row names the whole object (the world row is refused above because it has no object).
    if (row->link != kNoLink) {
        view->selectLink(row->object, row->link);
    }
    else {
        view->selectObject(row->object);
    }
}

void SceneObjectTreePanel::onItemChanged(QTreeWidgetItem* item)
{
    if (rebuilding_) {
        return;
    }
    const RowInfo*   row  = rowOf(item);
    SceneRenderView* view = this->view();
    if (row == nullptr || view == nullptr || row->object == nullptr || row->link != kNoLink) {
        return; // only object rows carry a check box
    }
    const bool visible = item->checkState(0) == Qt::Checked;
    if (view->isObjectVisible(row->object) != visible) {
        view->setObjectVisible(row->object, visible);
    }
}

void SceneObjectTreePanel::showContextMenu(const QPoint& position)
{
    if (!isEditableScene()) {
        return; // a device definition owns no workcell, so there is nothing these verbs could edit
    }

    QTreeWidgetItem* item = tree_->itemAt(position);
    if (item != nullptr) {
        clickItem(item); // the row the menu opens on is what the commands' selection fallback names
    }
    const RowInfo* found     = rowOf(item);
    const bool     on_object = found != nullptr && found->object != nullptr && found->link == kNoLink;
    // The name is captured before the menu runs a nested loop: a row record is only valid until the next rebuild.
    const vn::String name = on_object ? found->object->name() : vn::String{};

    QMenu menu(tree_);
    QAction* import_device  = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Import device…")));
    QAction* import_object  = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Import rigid object…")));
    QAction* add_coordinate = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Add coordinate…")));
    menu.addSeparator();
    QAction* rename_object = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Rename object…")));
    QAction* mount_object  = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Mount on…")));
    QAction* remove_object = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Remove object")));
    rename_object->setEnabled(on_object);
    mount_object->setEnabled(on_object);
    remove_object->setEnabled(on_object);

    QAction* chosen = menu.exec(tree_->viewport()->mapToGlobal(position));
    if (chosen == import_device) {
        requestImportDevice();
    }
    else if (chosen == import_object) {
        requestImportObject();
    }
    else if (chosen == add_coordinate) {
        requestAddCoordinate();
    }
    else if (chosen == rename_object) {
        requestRenameObject();
    }
    else if (chosen == mount_object) {
        requestMountObject();
    }
    else if (chosen == remove_object) {
        removeObject(name);
    }
}

bool SceneObjectTreePanel::removeObject(const vn::String& name)
{
    if (!isEditableScene() || name.empty()) {
        return false;
    }
    return runEdit(u8"remove_object", vn::appfw::CommandArguments::fromValues({ { u8"object", vn::appfw::CommandValue(name) } }));
}

} // namespace robotstudio

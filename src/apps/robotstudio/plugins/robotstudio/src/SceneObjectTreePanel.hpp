#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPoint>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include "PanelBase.hpp"
#include "RobotRenderView.hpp"
#include "RobotSceneBuild.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.structure`: the current document's objects as rows, with visibility and a selection readout.
 *
 * @details
 * - ROWS ARE THE DOCUMENT'S OWN TREE (2.10): for a scene, every object in frame-tree order (the world frame excluded,
 *   because it is not a row the user can pick); under a device, the link/joint chain it is built from. Nothing is
 *   cached: every content change clears and rebuilds the rows, which is what keeps a removed object from leaving a row
 *   behind (`P6`).
 * - THE PANEL OWNS NO STATE: the check box writes `RobotRenderView::setObjectVisible` and the row click calls
 *   `selectObject`; both live in the view, so the document stays clean and a rebuild of the picture keeps them (`2.9`).
 * - A SELECTION IS FOLLOWED BOTH WAYS: picking in the picture selects the row (and the link row when a leaf was picked),
 *   and clicking a row selects in the picture. `onViewStateChanged()` only moves the selection marker and refreshes the
 *   readout - it never rebuilds rows, so the user's expanded branches survive.
 * - The readout answers in the document's frame: the pose comes from `Frame::frameInFrame(object, source.root, state)`
 *   and the size from the box the view itself would frame, so the numbers match what is on screen.
 * - The row's context menu is the scene's edit surface, and it binds names only: Import, Rename, Mount and Remove
 *   dispatch `add_rigid_object`, `rename_object`, `mount_object` and `remove_object`, so the panel has one writer and
 *   every surface (a future ribbon, a script) reaches the same rule (`2.12`, `C8`). The verbs exist only for a scene
 *   document, because a device definition owns no workcell to edit.
 */
class SceneObjectTreePanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit SceneObjectTreePanel(QWidget* parent = nullptr)
      : PanelBase(new QWidget(parent))
    {
        auto* root   = new QVBoxLayout(impl<QWidget>());
        auto* layout = new QGridLayout();
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setHorizontalSpacing(12);
        layout->setVerticalSpacing(6);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ robotText(vn::appfw::translate(u8"robotstudio", u8"Name")),
                                 robotText(vn::appfw::translate(u8"robotstudio", u8"Kind")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->setSelectionMode(QAbstractItemView::SingleSelection);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        selected_label_ = new QLabel(impl<QWidget>());
        pose_label_     = new QLabel(impl<QWidget>());
        size_label_     = new QLabel(impl<QWidget>());
        for (QLabel* label : { selected_label_, pose_label_, size_label_ }) {
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        }

        auto* readout = new QWidget(impl<QWidget>());
        auto* grid    = new QGridLayout(readout);
        grid->setContentsMargins(8, 0, 8, 8);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);
        addReadoutRow(grid, 0, vn::appfw::translate(u8"robotstudio", u8"Selected"), selected_label_, readout);
        addReadoutRow(grid, 1, vn::appfw::translate(u8"robotstudio", u8"Pose"), pose_label_, readout);
        addReadoutRow(grid, 2, vn::appfw::translate(u8"robotstudio", u8"Size"), size_label_, readout);
        root->addWidget(readout, 0);

        // A click selects what the row names; a check box shows or hides the object. Both are the view's state (2.9),
        // so this class only forwards the gesture.
        QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { clickItem(item); });
        QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });
        tree_->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(tree_, &QTreeWidget::customContextMenuRequested, tree_,
                         [this](const QPoint& position) { showContextMenu(position); });

        rebuild();
    }

  public:
    /// Number of rows, in the order they are shown (a parent before its children).
    int rowCount() const
    {
        return static_cast<int>(rows_.size());
    }

    /// The row's name column.
    QString rowText(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /// The row's kind column ("Device", "Rigid object", "Link", or the joint type).
    QString rowKind(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /// Whether the row's check box is on; a link/joint row is never checkable and answers false.
    bool rowChecked(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->checkState(0) == Qt::Checked;
    }

    /// Whether the row carries the selection marker.
    bool rowSelected(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /// Clicks a row the way a mouse click does: the view takes the selection, the panel follows it.
    void clickRow(int row)
    {
        clickItem(itemAt(row));
    }

    /// Toggles the row's check box through the same path a user's click takes.
    void toggleRow(int row, bool visible)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked); // goes through itemChanged
        }
    }

    /// The "Selected" readout.
    QString selectedText() const
    {
        return selected_label_->text();
    }

    /// The "Pose" readout (translation in the document's root frame).
    QString poseText() const
    {
        return pose_label_->text();
    }

    /// The "Size" readout (the box the view would frame).
    QString sizeText() const
    {
        return size_label_->text();
    }

    /// Whether the current document is a scene whose objects these verbs can edit.
    bool isEditableScene() const
    {
        return document() != nullptr && document()->workcell() != nullptr;
    }

    /// The context menu's Import entry: asks the declared form of `add_rigid_object`.
    void requestImportObject()
    {
        runCommandFromUi(u8"add_rigid_object");
    }

    /// The context menu's Rename entry: asks the declared form of `rename_object`.
    void requestRenameObject()
    {
        runCommandFromUi(u8"rename_object");
    }

    /// The context menu's Mount entry: asks the declared form of `mount_object`.
    void requestMountObject()
    {
        runCommandFromUi(u8"mount_object");
    }

    /**
     * @brief The context menu's Remove entry for one row, through `remove_object`.
     *
     * @param row The row (an object row; a link or joint row names the device itself).
     * @return true when the object was removed; false when it was refused or the row names no object.
     */
    bool removeObjectRow(int row)
    {
        const RowInfo* found = rowOf(itemAt(row));
        return found != nullptr && found->object != nullptr && removeObject(found->object->name());
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override
    {
        syncSelection();
    }

  private:
    /// What one row stands for; a borrowed object and, inside a device, the link it names.
    struct RowInfo {
        QTreeWidgetItem*                             item{ nullptr };
        vn::raw_ptr<const vn::robotics::workcell::SceneObject> object{ nullptr };
        /// Index into `Device::links()`, or `kNoLink` for the object row itself.
        std::uint32_t link{ kNoLink };
    };

    /**
     * @brief Adds one object row and its children.
     *
     * @param parent   The parent row, or null for a top-level object.
     * @param source   The document's scene (borrowed for the call).
     * @param view     The view, or null when the document is not presented.
     * @param index    Index of the object in `source.objects`.
     * @param children Per-object child indices, resolved once per rebuild.
     */
    void addObjectRow(QTreeWidgetItem* parent, const SceneSource& source, const RobotRenderView* view, std::size_t index,
                      const std::vector<std::vector<std::size_t>>& children);

    /**
     * @brief Adds the link/joint chain of a device under its object row.
     *
     * @param parent  The device's row.
     * @param object  The device as a scene object.
     * @param device  The device whose chain to show.
     */
    void addChainRows(QTreeWidgetItem* parent, vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                      const vn::robotics::workcell::Device& device);

    /**
     * @brief Adds one link row, then the joints hanging from it and the links they carry.
     *
     * @param parent      The parent row (the device row for the base link, else the parent joint's row).
     * @param object      The device as a scene object.
     * @param device      The device that owns the links.
     * @param link_index  Index of the link to add.
     * @param visited     Links already on this path (a repeated link would otherwise recurse forever).
     */
    void addLinkRow(QTreeWidgetItem* parent, vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                    const vn::robotics::workcell::Device& device, std::size_t link_index, std::vector<bool>& visited);

    /**
     * @brief Adds a row for one row record.
     *
     * @param parent The parent row, or null for a top-level row.
     * @param text   The name column.
     * @param kind   The kind column.
     * @param object The object the row selects.
     * @param link   The link inside it, or `kNoLink`.
     * @param checkable Whether the row carries a visibility check box (object rows only).
     * @param checked The initial check state (object rows only).
     * @return The new row's item.
     */
    QTreeWidgetItem* addRow(QTreeWidgetItem* parent, const QString& text, const QString& kind,
                            vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link,
                            bool checkable, bool checked);

    /// Moves the selection marker to the view's selection and refreshes the readout.
    void syncSelection();

    /// Writes the readout for the view's selection.
    void updateReadout();

    /// Forwards a row click to the view as a selection.
    void clickItem(QTreeWidgetItem* item);

    /// Forwards a check-box change to the view as a visibility decision.
    void onItemChanged(QTreeWidgetItem* item);

    /// Opens the scene's edit menu at @p position and dispatches the chosen entry.
    void showContextMenu(const QPoint& position);

    /**
     * @brief Removes one object through `remove_object`.
     *
     * @param name The object name; a name rather than a pointer, because the edit destroys what it names.
     * @return true when the command succeeded.
     */
    bool removeObject(const vn::String& name);

    /// The row behind an item, or null.
    [[nodiscard]] const RowInfo* rowOf(const QTreeWidgetItem* item) const
    {
        if (item == nullptr) {
            return nullptr;
        }
        const int row = item->data(0, Qt::UserRole).toInt();
        return row >= 0 && row < static_cast<int>(rows_.size()) ? &rows_[static_cast<std::size_t>(row)] : nullptr;
    }

    [[nodiscard]] QTreeWidgetItem* itemAt(int row) const
    {
        return row >= 0 && row < static_cast<int>(rows_.size()) ? rows_[static_cast<std::size_t>(row)].item : nullptr;
    }

    /**
     * @brief Adds one "caption + value" readout row.
     *
     * @param grid   The readout grid.
     * @param row    Row index.
     * @param name   The caption.
     * @param value  The value label.
     * @param parent The readout's widget.
     */
    static void addReadoutRow(QGridLayout* grid, int row, const vn::String& name, QLabel* value, QWidget* parent)
    {
        grid->addWidget(new QLabel(robotText(name), parent), row, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(value, row, 1);
    }

    /**
     * @brief The kind column of one scene object.
     *
     * @param object The object to name.
     * @return The translated kind.
     */
    static QString objectKindText(const vn::robotics::workcell::SceneObject& object)
    {
        return object.kind() == vn::robotics::workcell::SceneObjectKind::Device
                 ? robotText(vn::appfw::translate(u8"robotstudio", u8"Device"))
                 : robotText(vn::appfw::translate(u8"robotstudio", u8"Rigid object"));
    }

    /**
     * @brief Formats three doubles for a readout.
     *
     * @param x X component.
     * @param y Y component.
     * @param z Z component.
     * @return The three values, locale formatted.
     */
    static QString tripleText(double x, double y, double z)
    {
        const QLocale locale;
        return QStringLiteral("%1, %2, %3").arg(locale.toString(x, 'g', 4), locale.toString(y, 'g', 4), locale.toString(z, 'g', 4));
    }

  private:
    QTreeWidget*          tree_{ nullptr };
    QLabel*               selected_label_{ nullptr };
    QLabel*               pose_label_{ nullptr };
    QLabel*               size_label_{ nullptr };
    std::vector<RowInfo>  rows_;
    /// Set while the rows are being built or the readout is rewritten: a programmatic change is not a user's.
    bool                  rebuilding_{ false };
};

inline void SceneObjectTreePanel::rebuild()
{
    rebuilding_ = true;
    tree_->clear();
    rows_.clear();

    RobotDocument*          document = this->document();
    const RobotRenderView*  view     = this->view();
    const SceneSource       source   = document != nullptr ? document->sceneSource() : SceneSource{};

    if (document == nullptr || source.objects.empty()) {
        rebuilding_ = false;
        syncSelection();
        return;
    }

    // The nesting is the document's: an object hangs under the object that owns the frame its base frame is mounted on,
    // and an object mounted outside this scene (a device document's own base, a parent not in the list) is a root.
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
        addObjectRow(nullptr, source, view, root, children);
    }

    rebuilding_ = false;
    syncSelection();
}

inline void SceneObjectTreePanel::addObjectRow(QTreeWidgetItem* parent, const SceneSource& source,
                                              const RobotRenderView* view, std::size_t index,
                                              const std::vector<std::vector<std::size_t>>& children)
{
    const vn::robotics::workcell::SceneObject* object = source.objects[index];
    if (object == nullptr) {
        return;
    }
    QTreeWidgetItem* item =
      addRow(parent, robotText(object->name()), objectKindText(*object), object, kNoLink, true,
             view == nullptr || view->isObjectVisible(object));

    if (const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object)) {
        addChainRows(item, object, *device);
    }
    for (const std::size_t child : children[index]) {
        addObjectRow(item, source, view, child, children);
    }
}

inline void SceneObjectTreePanel::addChainRows(QTreeWidgetItem* parent,
                                              vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                                              const vn::robotics::workcell::Device& device)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (links.empty()) {
        return;
    }
    // The chain starts at the link no joint hangs above: that link's base frame is the device's base frame.
    std::vector<bool> has_parent(links.size(), false);
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device.joints()) {
        if (joint == nullptr) {
            continue;
        }
        for (std::size_t index = 0; index < links.size(); ++index) {
            if (joint->childLink() == links[index]) {
                has_parent[index] = true;
            }
        }
    }

    std::vector<bool> visited(links.size(), false);
    for (std::size_t index = 0; index < links.size(); ++index) {
        if (!has_parent[index]) {
            addLinkRow(parent, object, device, index, visited);
            break; // a serial chain has one base link; nothing else is reachable from it
        }
    }
}

inline void SceneObjectTreePanel::addLinkRow(QTreeWidgetItem* parent, vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                                            const vn::robotics::workcell::Device& device, std::size_t link_index,
                                            std::vector<bool>& visited)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (link_index >= links.size() || links[link_index] == nullptr || visited[link_index]) {
        return;
    }
    visited[link_index] = true;
    const vn::raw_ptr<vn::robotics::workcell::Link> link = links[link_index];
    QTreeWidgetItem* item = addRow(parent, robotText(link->name()), robotText(vn::appfw::translate(u8"robotstudio", u8"Link")),
                                  object, static_cast<std::uint32_t>(link_index), false, true);

    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device.joints()) {
        if (joint == nullptr || joint->parentLink() != link) {
            continue;
        }
        // A joint is not an object: clicking its row selects the device it belongs to, which is what the picture can
        // highlight (2.9).
        QTreeWidgetItem* joint_item = addRow(item, robotText(joint->name()), jointKindText(*joint), object, kNoLink, false, true);
        if (const vn::raw_ptr<vn::robotics::workcell::Link> child = joint->childLink()) {
            for (std::size_t index = 0; index < links.size(); ++index) {
                if (links[index] == child) {
                    addLinkRow(joint_item, object, device, index, visited);
                    break;
                }
            }
        }
    }
}

inline QTreeWidgetItem* SceneObjectTreePanel::addRow(QTreeWidgetItem* parent, const QString& text, const QString& kind,
                                                    vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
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

inline void SceneObjectTreePanel::syncSelection()
{
    tree_->clearSelection();

    const RobotRenderView* view   = this->view();
    const auto             object = view != nullptr ? view->selectedObject() : nullptr;
    if (object != nullptr) {
        const std::uint32_t link = view->selectedLink();
        QTreeWidgetItem*    chosen = nullptr;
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
    updateReadout();
}

inline void SceneObjectTreePanel::updateReadout()
{
    const RobotRenderView* view     = this->view();
    RobotDocument*         document = this->document();
    const auto             object   = view != nullptr ? view->selectedObject() : nullptr;
    if (document == nullptr || view == nullptr || object == nullptr) {
        const QString none = robotText(vn::appfw::translate(u8"robotstudio", u8"— (nothing selected)"));
        selected_label_->setText(none);
        pose_label_->setText(QStringLiteral("—"));
        size_label_->setText(QStringLiteral("—"));
        return;
    }

    const SceneSource source = document->sceneSource();

    // The selected element: the link when a leaf was picked, the object otherwise. Its pose is asked the one way a
    // pose is asked in this product.
    const vn::robotics::kinematics::Frame* frame = object->baseFrame();
    QString                                name  = robotText(object->name());
    const auto*                            device = dynamic_cast<const vn::robotics::workcell::Device*>(object);
    if (device != nullptr && view->selectedLink() != kNoLink) {
        const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
        if (view->selectedLink() < links.size() && links[view->selectedLink()] != nullptr) {
            frame = links[view->selectedLink()]->baseFrame();
            name  = robotText(links[view->selectedLink()]->name());
        }
    }
    selected_label_->setText(name);

    if (frame != nullptr && source.root != nullptr && source.state != nullptr) {
        const vn::math::Isometry3d pose =
          vn::robotics::kinematics::Frame::frameInFrame(frame, source.root, *source.state);
        pose_label_->setText(tripleText(pose.translation.x, pose.translation.y, pose.translation.z));
    }
    else {
        pose_label_->setText(QStringLiteral("—"));
    }

    vn::geom::spatial::Aabbd box;
    if (view->objectBounds(object, box)) {
        const vn::math::Vec3d size = box.size();
        size_label_->setText(tripleText(size.x, size.y, size.z));
    }
    else {
        size_label_->setText(QStringLiteral("—"));
    }
}

inline void SceneObjectTreePanel::clickItem(QTreeWidgetItem* item)
{
    if (rebuilding_) {
        return;
    }
    const RowInfo*         row  = rowOf(item);
    RobotRenderView*       view = this->view();
    if (row == nullptr || view == nullptr || row->object == nullptr) {
        return;
    }
    view->selectObject(row->object); // the view owns the selection; the row only names what to select
}

inline void SceneObjectTreePanel::onItemChanged(QTreeWidgetItem* item)
{
    if (rebuilding_) {
        return;
    }
    const RowInfo*         row  = rowOf(item);
    RobotRenderView*       view = this->view();
    if (row == nullptr || view == nullptr || row->object == nullptr || row->link != kNoLink) {
        return; // only object rows carry a check box
    }
    const bool visible = item->checkState(0) == Qt::Checked;
    if (view->isObjectVisible(row->object) != visible) {
        view->setObjectVisible(row->object, visible);
    }
}

inline void SceneObjectTreePanel::showContextMenu(const QPoint& position)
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
    QAction* import_object = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Import rigid object…")));
    menu.addSeparator();
    QAction* rename_object = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Rename object…")));
    QAction* mount_object  = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Mount on…")));
    QAction* remove_object = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Remove object")));
    rename_object->setEnabled(on_object);
    mount_object->setEnabled(on_object);
    remove_object->setEnabled(on_object);

    QAction* chosen = menu.exec(tree_->viewport()->mapToGlobal(position));
    if (chosen == import_object) {
        requestImportObject();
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

inline bool SceneObjectTreePanel::removeObject(const vn::String& name)
{
    if (!isEditableScene() || name.empty()) {
        return false;
    }
    return runEdit(u8"remove_object", vn::appfw::CommandArguments::fromValues({ { u8"object", vn::appfw::CommandValue(name) } }));
}

} // namespace robotstudio

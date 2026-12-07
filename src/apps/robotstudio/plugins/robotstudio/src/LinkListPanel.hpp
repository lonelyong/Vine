#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <QAction>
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
#include <vine/appfw/Translation.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/Summaries.hpp>

#include "PanelBase.hpp"
#include "RobotRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.links`: the kinematic chain of the device the builder surfaces name, as rows.
 *
 * @details
 * - THE CHAIN, NOT THE SCENE: the structure panel shows the document's object tree; this panel shows one device's
 *   definition - the base link at the root, each joint as the edge to the link it carries, and the visual/collision
 *   counts of every link. That is the view a device builder needs while `add_link` grows the chain (`2.17`).
 * - WHICH DEVICE is `PanelBase::builderDevice()`: a device document's own definition, or the device the picture
 *   selected in a scene. Nothing is cached; the next event re-asks.
 * - WHICH LINK is `PanelBase::builderLink()`: the picked link, else the base link. A row click writes that selection
 *   into the view, so the picture, this list and the info panel name one link (`2.9`).
 * - A ROW'S CONTEXT MENU IS THE BUILDER'S ACTION SURFACE: Add link opens the declared form (the parent falls back to
 *   the selection the click set) and Remove link dispatches `remove_link` with the row's link. Both are commands; this
 *   panel writes nothing (`C8`, `2.17`). The actions exist only for a document that IS a definition, because a scene
 *   shows devices it does not own.
 * - A REFRESH FROM THE VIEW ONLY MOVES THE MARKER: `onViewStateChanged()` never replaces the rows, because a pose
 *   change arrives inside a slider's signal and re-building the tree there would delete a widget mid-handler (`C17`).
 */
class LinkListPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit LinkListPanel(QWidget* parent = nullptr)
      : PanelBase(new QWidget(parent))
    {
        auto* root = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(0, 0, 0, 0);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(4);
        tree_->setHeaderLabels({ robotText(vn::appfw::translate(u8"robotstudio", u8"Name")),
                                 robotText(vn::appfw::translate(u8"robotstudio", u8"Kind")),
                                 robotText(vn::appfw::translate(u8"robotstudio", u8"Visuals")),
                                 robotText(vn::appfw::translate(u8"robotstudio", u8"Collisions")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->setSelectionMode(QAbstractItemView::SingleSelection);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        tree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        tree_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        chain_label_ = new QLabel(impl<QWidget>());
        chain_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        chain_label_->setContentsMargins(8, 0, 8, 8);
        root->addWidget(chain_label_, 0);

        QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { clickItem(item); });

        // The builder's actions live on the row they name (the reference tool's context menu): Add grows the chain,
        // Remove deletes the link the row names. Both go through commands; this panel still writes nothing (`C8`).
        tree_->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(tree_, &QTreeWidget::customContextMenuRequested, tree_,
                         [this](const QPoint& pos) { showContextMenu(pos); });

        rebuild();
    }

  public:
    /// Number of rows, in the order they are shown (a link before the joint and the links under it).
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

    /// The row's kind column ("Link", or the joint's type).
    QString rowKind(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /// Whether the row is the selection marker.
    bool rowSelected(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /// The readout under the tree: the chain's link / joint / degree-of-freedom counts.
    QString chainText() const
    {
        return chain_label_->text();
    }

    /// The view's selection is this row's link; a link row is preferred over the joint row that also names it.
    int selectedRow() const
    {
        for (std::size_t index = 0; index < rows_.size(); ++index) {
            if (rows_[index].item->isSelected()) {
                return static_cast<int>(index);
            }
        }
        return -1;
    }

    /// Selects a row's link in the view, as a click would.
    void clickRow(int row)
    {
        clickItem(itemAt(row));
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override
    {
        syncSelection();
    }

  private:
    /// One row: the link it names and whether the row IS that link (a joint row names its child link).
    struct RowInfo {
        QTreeWidgetItem* item{ nullptr };
        std::uint32_t    link{ 0 };
        bool             is_link{ false };
    };

    /**
     * @brief Adds one link row, then the joints that hang from it and the links those carry.
     *
     * @param parent      The parent row, or null for the base link.
     * @param device      The device being listed.
     * @param link_index  The link's index in `Device::links()`.
     * @param children    The joints grouped by parent link index.
     * @param visited     The links already listed, so a malformed graph cannot recurse forever.
     */
    void addLinkRow(QTreeWidgetItem* parent, const vn::robotics::workcell::Device& device, std::size_t link_index,
                    const std::vector<std::vector<const vn::robotics::workcell::Joint*>>& children,
                    std::vector<bool>& visited);

    /**
     * @brief Adds one row.
     *
     * @param parent      The parent row, or null for a top-level row.
     * @param name        The name column.
     * @param kind        The kind column.
     * @param visuals     The visual count column.
     * @param collisions  The collision count column.
     * @param link        The link the row names.
     * @param is_link     Whether this row IS that link.
     * @return The new row's item.
     */
    QTreeWidgetItem* addRow(QTreeWidgetItem* parent, const QString& name, const QString& kind, const QString& visuals,
                            const QString& collisions, std::uint32_t link, bool is_link);

    /// Moves the selection marker to the link the builder surfaces name.
    void syncSelection();

    /// Forwards a row click to the view as a link selection.
    void clickItem(QTreeWidgetItem* item);

    /**
     * @brief Shows the row's builder actions: Add link, Remove link.
     *
     * @param pos The context-menu position inside the tree's viewport.
     */
    void showContextMenu(const QPoint& pos);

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
     * @brief The index of one link inside a chain-order vector.
     *
     * @param links The links.
     * @param link  The link to find.
     * @return Its index, or `Device::links().size()` when absent.
     */
    static std::size_t indexOfLink(const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>>& links,
                                   const vn::robotics::workcell::Link* link)
    {
        for (std::size_t index = 0; index < links.size(); ++index) {
            if (links[index] == link) {
                return index;
            }
        }
        return links.size();
    }

  private:
    QTreeWidget*         tree_{ nullptr };
    QLabel*              chain_label_{ nullptr };
    std::vector<RowInfo> rows_;
    /// Set while the rows are being built: a programmatic change is not a user's.
    bool                 rebuilding_{ false };
};

inline void LinkListPanel::rebuild()
{
    rebuilding_ = true;
    tree_->clear();
    rows_.clear();
    chain_label_->clear();

    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        rebuilding_ = false;
        syncSelection();
        return;
    }

    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    std::vector<std::vector<const vn::robotics::workcell::Joint*>> children(links.size());
    std::vector<bool> has_parent(links.size(), false);
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device->joints()) {
        if (joint == nullptr) {
            continue;
        }
        const std::size_t parent = indexOfLink(links, joint->parentLink());
        const std::size_t child  = indexOfLink(links, joint->childLink());
        if (parent < links.size() && child < links.size()) {
            children[parent].push_back(joint);
            has_parent[child] = true;
        }
    }

    std::size_t base = links.size();
    for (std::size_t index = 0; index < links.size(); ++index) {
        if (!has_parent[index]) {
            base = index;
            break;
        }
    }

    std::vector<bool> visited(links.size(), false);
    if (base < links.size()) {
        addLinkRow(nullptr, *device, base, children, visited);
    }

    const kit::DeviceSummary summary = kit::deviceSummary(*device);
    const QString links_text    = robotText(vn::appfw::translate(u8"robotstudio", u8"Links"));
    const QString joints_text   = robotText(vn::appfw::translate(u8"robotstudio", u8"Joints"));
    const QString dof_text      = robotText(vn::appfw::translate(u8"robotstudio", u8"Degrees of freedom"));
    const QString separator     = QStringLiteral("  ·  ");
    chain_label_->setText(links_text + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.link_count))
                          + separator + joints_text + QStringLiteral(": ")
                          + QString::number(static_cast<qulonglong>(summary.joint_count)) + separator + dof_text
                          + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.dof)));

    rebuilding_ = false;
    syncSelection();
}

inline void LinkListPanel::addLinkRow(
  QTreeWidgetItem* parent, const vn::robotics::workcell::Device& device, std::size_t link_index,
  const std::vector<std::vector<const vn::robotics::workcell::Joint*>>& children, std::vector<bool>& visited)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (link_index >= links.size() || links[link_index] == nullptr || visited[link_index]) {
        return;
    }
    visited[link_index] = true;

    const vn::robotics::workcell::Link* const link = links[link_index];
    QTreeWidgetItem* const item =
      addRow(parent, robotText(link->name()), robotText(vn::appfw::translate(u8"robotstudio", u8"Link")),
             QString::number(static_cast<qulonglong>(link->body().visuals().size())),
             QString::number(static_cast<qulonglong>(link->body().collisions().size())),
             static_cast<std::uint32_t>(link_index), true);

    for (const vn::robotics::workcell::Joint* const joint : children[link_index]) {
        const std::size_t child = indexOfLink(links, joint->childLink());
        QTreeWidgetItem* const joint_item =
          addRow(item, robotText(joint->name()), jointKindText(*joint), QString(), QString(),
                 child < links.size() ? static_cast<std::uint32_t>(child) : 0u, false);
        if (child < links.size()) {
            addLinkRow(joint_item, device, child, children, visited);
        }
    }
}

inline QTreeWidgetItem* LinkListPanel::addRow(QTreeWidgetItem* parent, const QString& name, const QString& kind,
                                                   const QString& visuals, const QString& collisions, std::uint32_t link,
                                                   bool is_link)
{
    auto* item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
    item->setText(0, name);
    item->setText(1, kind);
    item->setText(2, visuals);
    item->setText(3, collisions);

    const int row = static_cast<int>(rows_.size());
    rows_.push_back(RowInfo{ .item = item, .link = link, .is_link = is_link });
    item->setData(0, Qt::UserRole, row);
    return item;
}

inline void LinkListPanel::syncSelection()
{
    tree_->clearSelection();

    const vn::robotics::workcell::Device* device = builderDevice();
    if (device == nullptr) {
        return;
    }
    const std::uint32_t link = builderLink(*device);
    if (link == kNoLink) {
        return;
    }

    QTreeWidgetItem* chosen = nullptr;
    for (const RowInfo& row : rows_) {
        if (row.link != link) {
            continue;
        }
        if (row.is_link) {
            chosen = row.item;
            break;
        }
        if (chosen == nullptr) {
            chosen = row.item; // the joint row that carries this link; a link row would win
        }
    }
    if (chosen != nullptr) {
        chosen->setSelected(true);
        tree_->scrollToItem(chosen);
    }
}

inline void LinkListPanel::clickItem(QTreeWidgetItem* item)
{
    if (rebuilding_) {
        return;
    }
    const RowInfo*                        row    = rowOf(item);
    const vn::robotics::workcell::Device* device = builderDevice();
    RobotRenderView*                      found  = view();
    if (row == nullptr || device == nullptr || found == nullptr) {
        return;
    }
    found->selectLink(device, row->link);
}

inline void LinkListPanel::showContextMenu(const QPoint& pos)
{
    // The builder's actions edit a DEFINITION; a scene shows devices owned by the workcell, and editing those is the
    // device editor's job (the reference tool separates the two editors the same way).
    if (document() == nullptr || document()->definitionDevice() == nullptr) {
        return;
    }

    QTreeWidgetItem* const item = tree_->itemAt(pos);
    const RowInfo* const   row  = rowOf(item);
    if (row == nullptr || row->link == kNoLink) {
        return;
    }

    // A right click selects what it names, so the picture, the info panel and the action all act on one link.
    clickItem(item);

    QMenu menu(tree_);
    QAction* const add    = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Add link")));
    QAction* const remove = menu.addAction(robotText(vn::appfw::translate(u8"robotstudio", u8"Remove link")));
    menu.addSeparator();

    QAction* const chosen = menu.exec(tree_->viewport()->mapToGlobal(pos));
    if (chosen == add) {
        // The declared form collects the name/joint/axis/offset; the parent falls back to the selection this click set.
        runCommandFromUi(u8"add_link");
    }
    else if (chosen == remove) {
        const vn::robotics::workcell::Device* device = builderDevice();
        if (device == nullptr) {
            return;
        }
        const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
        if (row->link >= links.size() || links[row->link] == nullptr) {
            return;
        }
        (void)runEdit(u8"remove_link", vn::appfw::CommandArguments::fromValues(
                                        { { vn::String(u8"link"), vn::appfw::CommandValue(links[row->link]->name()) } }));
    }
}

} // namespace robotstudio

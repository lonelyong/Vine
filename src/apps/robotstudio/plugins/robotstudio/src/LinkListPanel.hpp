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
#include <vine/robotics/workcell/Link.hpp>
#include <robotstudio/kit/Chain.hpp>
#include <robotstudio/kit/Summaries.hpp>

#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.links`: the kinematic chain of the device the builder surfaces name, as rows.
 *
 * @details
 * - THE CHAIN, NOT THE SCENE: the structure panel shows the document's object tree; this panel shows one device's
 *   definition - one row per link, the base link at the root and every other link under the link that carries it,
 *   with its kind and its visual/collision counts. That is the view a device builder needs while `add_link` grows the
 *   chain (`2.17`, `3.13`).
 * - THE JOINT IS THE EDGE, NOT A ROW: the joint that carries a link nests that link under its parent link and states
 *   nothing else here - its type, axis, limits and value are the information panel's facts (`3.14`). A row of its own
 *   would name one link twice (the joint and the link it carries) and put the connection where the list shows links.
 * - THE KIND COLUMN STATES WHAT THE LINK IS: a definition built today carries ordinary links, so every row states
 *   `Link`; a definition that carries a camera or a projector states that there, which is the column's subject
 *   (`RS16`).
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
        tree_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Name")),
                                 productText(vn::appfw::translate(u8"robotstudio", u8"Kind")),
                                 productText(vn::appfw::translate(u8"robotstudio", u8"Visuals")),
                                 productText(vn::appfw::translate(u8"robotstudio", u8"Collisions")) });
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

    /// The row's kind column: what the link IS (an ordinary link today; a camera or a projector once one exists).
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

    /// The row the view's selection names, or -1 when no row is marked.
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
    /// One row: the link it names.
    struct RowInfo {
        QTreeWidgetItem* item{ nullptr };
        std::uint32_t    link{ 0 };
    };

    /**
     * @brief Adds one row.
     *
     * @param parent      The parent row, or null for a top-level row.
     * @param name        The name column.
     * @param kind        The kind column.
     * @param visuals     The visual count column.
     * @param collisions  The collision count column.
     * @param link        The link the row names.
     * @return The new row's item.
     */
    QTreeWidgetItem* addRow(QTreeWidgetItem* parent, const QString& name, const QString& kind, const QString& visuals,
                            const QString& collisions, std::uint32_t link);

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

    // The chain is the kit's walk, the same one the scene tree shows (2.25): the base link first, then each link's
    // subtree. A link hangs under its parent link's row, and the joint that carries it IS that edge rather than a row
    // of its own (3.13); `ChainLink::joint` stays the kit's answer for a surface that names it (3.14).
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
    std::vector<QTreeWidgetItem*> link_rows(links.size(), nullptr);
    for (const kit::ChainLink& node : kit::deviceChain(*device)) {
        if (node.link_index >= links.size() || links[node.link_index] == nullptr) {
            continue;
        }
        const vn::robotics::workcell::Link& link = *links[node.link_index];
        QTreeWidgetItem* const parent_row = node.parent_index.has_value() && *node.parent_index < link_rows.size()
                                              ? link_rows[*node.parent_index]
                                              : nullptr;
        link_rows[node.link_index] =
          addRow(parent_row, productText(link.name()),
                 productText(vn::appfw::translate(u8"robotstudio", u8"Link")),
                 QString::number(static_cast<qulonglong>(link.body().visuals().size())),
                 QString::number(static_cast<qulonglong>(link.body().collisions().size())), node.link_index);
    }

    const kit::DeviceSummary summary = kit::deviceSummary(*device);
    const QString links_text    = productText(vn::appfw::translate(u8"robotstudio", u8"Links"));
    const QString joints_text   = productText(vn::appfw::translate(u8"robotstudio", u8"Joints"));
    const QString dof_text      = productText(vn::appfw::translate(u8"robotstudio", u8"Degrees of freedom"));
    const QString separator     = QStringLiteral("  ·  ");
    chain_label_->setText(links_text + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.link_count))
                          + separator + joints_text + QStringLiteral(": ")
                          + QString::number(static_cast<qulonglong>(summary.joint_count)) + separator + dof_text
                          + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.dof)));

    rebuilding_ = false;
    syncSelection();
}

inline QTreeWidgetItem* LinkListPanel::addRow(QTreeWidgetItem* parent, const QString& name, const QString& kind,
                                                   const QString& visuals, const QString& collisions, std::uint32_t link)
{
    auto* item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
    item->setText(0, name);
    item->setText(1, kind);
    item->setText(2, visuals);
    item->setText(3, collisions);

    const int row = static_cast<int>(rows_.size());
    rows_.push_back(RowInfo{ .item = item, .link = link });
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
        if (row.link == link) {
            chosen = row.item;
            break;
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
    SceneRenderView*                      found  = view();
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
    QAction* const add    = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Add link")));
    QAction* const remove = menu.addAction(productText(vn::appfw::translate(u8"robotstudio", u8"Remove link")));
    menu.addSeparator();

    QAction* const chosen = menu.exec(tree_->viewport()->mapToGlobal(pos));
    if (chosen == add) {
        // The declared form collects the name, the parent link and the joint kind; an empty parent falls back to the
        // selection this click set, so adding under the clicked link is one Enter away (3.15).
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

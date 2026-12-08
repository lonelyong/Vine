#include "LinkListPanel.hpp"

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
#include <vine/appfw/CommandArguments.hpp>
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

LinkListPanel::LinkListPanel(QWidget* parent)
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

void LinkListPanel::onViewStateChanged()
{
    syncSelection();
}

void LinkListPanel::rebuild()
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
                 QString::number(static_cast<qulonglong>(link.visuals().size())),
                 QString::number(static_cast<qulonglong>(link.collisions().size())), node.link_index);
    }

    const kit::DeviceSummary summary = kit::deviceSummary(*device);
    const QString links_text  = productText(vn::appfw::translate(u8"robotstudio", u8"Links"));
    const QString joints_text = productText(vn::appfw::translate(u8"robotstudio", u8"Joints"));
    const QString dof_text    = productText(vn::appfw::translate(u8"robotstudio", u8"Degrees of freedom"));
    const QString separator   = QStringLiteral("  ·  ");
    chain_label_->setText(links_text + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.link_count))
                          + separator + joints_text + QStringLiteral(": ")
                          + QString::number(static_cast<qulonglong>(summary.joint_count)) + separator + dof_text
                          + QStringLiteral(": ") + QString::number(static_cast<qulonglong>(summary.dof)));

    rebuilding_ = false;
    syncSelection();
}

QTreeWidgetItem* LinkListPanel::addRow(QTreeWidgetItem* parent, const QString& name, const QString& kind,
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

void LinkListPanel::syncSelection()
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

void LinkListPanel::clickItem(QTreeWidgetItem* item)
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

void LinkListPanel::showContextMenu(const QPoint& pos)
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

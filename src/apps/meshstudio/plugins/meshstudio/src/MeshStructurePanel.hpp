#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QHeaderView>
#include <QPoint>
#include <QLabel>
#include <QLocale>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/Menu.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <meshstudio/kit/Operations.hpp>

#include "MeshDocument.hpp"
#include "MeshPanelStyle.hpp"
#include "MeshRenderView.hpp"
#include "MeshSelectionMenu.hpp"

namespace meshstudio
{

/**
 * @brief Structure panel: the current document's node tree (nodes, visibility, selection mirror) and size readout.
 *
 * @details
 * - It lists the model's own node tree (names, parent/child, each node's triangle entries) instead of a second document
 *   list; the tab strip already owns the open set (`G1`). The panel builds no parallel copy of the model.
 * - The panel owns no selection, visibility or selection-domain state: that state lives in the current document's
 *   view (`MeshRenderView`). The panel is only a reader/writer: the tree's selected rows are the view's node set
 *   (extended selection lets the user pick several nodes at once), double-clicking a row selects and frames that node
 *   through `frameNode()`, and toggling a checkbox hides or shows its subtree. These actions leave the document clean
 *   because they touch no model data. It mirrors the view's `visibilityChanged` signal into the checkboxes, so hiding
 *   through the ribbon command, pruning a hidden selection or `showAll()` keeps the tree in step with the view. The
 *   only panel-owned state is presentation: collapsed row indices survive a content rebuild of the same document and
 *   reset when another document is shown.
 * - The panel owns no domain switcher and no selection/domain readout: the shared status-bar mode button and
 *   selection summary own that presentation (`SelectionDomains` + `SelectionSummary`), and the view's `1`-`2`
 *   shortcuts still switch domains. The panel only mirrors the selected node set into the tree.
 * - Like `MeshInfoPanel` it is a header-only `Control` (no metadata, no signals), so GUI tests can include it.
 */
class MeshStructurePanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Parent for the internal QWidget; the dock re-parents it when it takes ownership.
     */
    explicit MeshStructurePanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        auto* root = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(8, 8, 8, 8);
        root->setSpacing(6);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ panelstyle::textOf(vn::appfw::translate("meshstudio", "Node")), panelstyle::textOf(vn::appfw::translate("meshstudio", "Triangles")) });
        if (QTreeWidgetItem* header_item = tree_->headerItem(); header_item != nullptr) {
            header_item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->setAlternatingRowColors(true);
        tree_->setAllColumnsShowFocus(true);
        tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        auto* header = tree_->header();
        header->setStretchLastSection(false); // the last column is a compact fact column, not spare working width
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        size_label_ = panelstyle::valueLabel(impl<QWidget>());

        auto* readout = new QWidget(impl<QWidget>());
        auto* footer  = new QVBoxLayout(readout);
        footer->setContentsMargins(0, 0, 0, 0);
        footer->setSpacing(2);
        footer->addWidget(panelstyle::captionLabel(panelstyle::textOf(vn::appfw::translate("meshstudio", "Size")), readout));
        footer->addWidget(size_label_);
        root->addWidget(readout, 0);

        // The tree's selected rows mirror the view's node set; checkbox toggles that node's subtree visibility. Both
        // forward the user action to the view, which owns the state (see the class note).
        QObject::connect(tree_, &QTreeWidget::itemSelectionChanged, tree_, [this]() { syncSelectionToView(); });
        QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });
        QObject::connect(tree_, &QTreeWidget::itemCollapsed, tree_, [this](QTreeWidgetItem* item) {
            if (!rebuilding_ && item != nullptr) {
                setNodeCollapsed(modelNodeOf(item), true);
            }
        });
        QObject::connect(tree_, &QTreeWidget::itemExpanded, tree_, [this](QTreeWidgetItem* item) {
            if (!rebuilding_ && item != nullptr) {
                setNodeCollapsed(modelNodeOf(item), false);
            }
        });
        QObject::connect(tree_, &QTreeWidget::itemDoubleClicked, tree_,
                         [this](QTreeWidgetItem* item, int) { frameRow(item); });

        // The row context menu is the same selection menu the 3D viewport offers, populated in a generic GUI Menu
        // with command-bound RibbonActions; the product policy filters the entries before they are added.
        tree_->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(tree_, &QTreeWidget::customContextMenuRequested, tree_,
                         [this](const QPoint& position) { showContextMenuAt(position); });

        clear();
    }

  public:
    /**
     * @brief Sets the product command policy that filters the context menu's command entries.
     *
     * @param policy Product policy (`AppConfig::commands`); copied.
     */
    void setCommandPolicy(const vn::appfw::CommandPolicy& policy)
    {
        command_policy_ = policy;
    }

    /**
     * @brief Makes the panel follow a document manager's current document and resolve its view from the window.
     *
     * @details
     * - The view owns selection; `MainWindow::centralDocumentHost()` answers the current document's view
     *   (`findView()`), so the panel stores no document-owned view pointer and cannot hold a stale pointer after the
     *   document closes.
     *
     * @param documents Manager to follow; borrowed and must outlive the panel.
     * @param window    Host window; borrowed, the panel resolves the central host through it.
     */
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        connections_.push_back(
            documents.current_changed.connect([this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        // A document's view is built lazily: the host announces the view once it exists, so the panel rebinds its
        // selection subscription even when the document became current before the view was created. The window names
        // its host only when the first document is shown, so the connection is also retried on document changes.
        ensureHostConnection();
        setDocument(documents.current());
    }

    /**
     * @brief Shows one document: rebuilds the node tree and size readout; a non-mesh document says so.
     *
     * @param document Document to show; nullptr means no current document.
     */
    void setDocument(vn::appfw::Document* document)
    {
        model_connection_.disconnect();
        disconnectViewConnections();
        ensureHostConnection();
        if (document != document_) {
            collapsed_nodes_.clear();
        }
        document_ = document;
        rebuild();
    }

  public:
    /// @return Row count in pre-order (root first, children after).
    int rowCount() const
    {
        return static_cast<int>(rows_.size());
    }

    /**
     * @brief Returns the text of @p row's first column.
     *
     * @param row Row index.
     * @return The row text, or an empty string when out of range.
     */
    QString rowText(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /**
     * @brief Returns the triangle count text of @p row's second column.
     *
     * @param row Row index.
     * @return The triangle count text, or an empty string when out of range.
     */
    QString rowTriangles(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /**
     * @brief Returns whether @p row is checked (that model node's own visibility flag).
     *
     * @param row Row index.
     * @return true when the row is checked; false when out of range.
     */
    bool rowChecked(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr && item->checkState(0) == Qt::Checked;
    }

    /**
     * @brief Returns whether @p row is selected (the view's selected model node).
     *
     * @param row Row index.
     * @return true when the row is selected; false when out of range.
     */
    bool rowSelected(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /**
     * @brief Simulates clicking @p row (replaces the node selection with that model node).
     *
     * @param row Row index.
     */
    void clickRow(int row)
    {
        selectRows({ row });
    }

    /**
     * @brief Simulates selecting a set of rows (replaces the view's node selection with those model nodes).
     *
     * @param rows Row indices; out-of-range entries are ignored.
     */
    void selectRows(const std::vector<int>& rows)
    {
        rebuilding_ = true;
        tree_->clearSelection();
        for (const int row : rows) {
            if (QTreeWidgetItem* item = itemAt(row)) {
                item->setSelected(true);
            }
        }
        rebuilding_ = false;
        syncSelectionToView();
    }

    /**
     * @brief Simulates toggling @p row's checkbox (hides or shows that model node's subtree).
     *
     * @param row     Row index.
     * @param visible true checks the row (shows), false unchecks it (hides).
     */
    void toggleRow(int row, bool visible)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked); // Goes through itemChanged, same path as a user.
        }
    }

    /// @return Whether @p row is expanded; false when out of range or collapsed.
    bool rowExpanded(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr && item->isExpanded();
    }

    /**
     * @brief Simulates collapsing or expanding @p row (a user action recorded across content rebuilds).
     *
     * @param row      Row index.
     * @param expanded true expands the row; false collapses it.
     */
    void setRowExpanded(int row, bool expanded)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setExpanded(expanded);
        }
    }

    /**
     * @brief Simulates double-clicking @p row: selects that node and frames it in the current view.
     *
     * @param row Row index.
     */
    void doubleClickRow(int row)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            clickRow(row);
            frameRow(item);
        }
    }

    /**
     * @brief Opens the selection context menu at @p position in the tree viewport's coordinates.
     *
     * @details
     * - A right-click on a row that is not already part of the selection selects that row first, so the menu acts on
     *   the row the pointer names; a right-click on an already-selected row keeps the multi-row set; empty space keeps
     *   the current selection. The menu is the product's selection menu filtered by the command policy; an empty menu
     *   is not shown.
     *
     * @param position Position in the tree viewport's coordinates.
     */
    void showContextMenuAt(const QPoint& position)
    {
        if (!hasMeshSelectionMenuCommands(command_policy_)) {
            return; // a right click whose whole menu is withheld is a no-op, including the selection change
        }
        QTreeWidgetItem* const item = tree_->itemAt(position);
        if (item != nullptr && !item->isSelected()) {
            const auto found = std::find(rows_.begin(), rows_.end(), item);
            if (found != rows_.end()) {
                selectRows({ static_cast<int>(found - rows_.begin()) });
            }
        }
        // Build after the selection change so the availability the entries bind to is the selection the menu acts on.
        vn::appfw::gui::Menu menu(impl<QWidget>());
        populateMeshSelectionMenu(menu, command_policy_);
        const QPoint global = tree_->viewport()->mapToGlobal(position);
        menu.exec(vn::appfw::gui::Point{ global.x(), global.y() });
    }

    /// @return The size readout text (world-space box extent in source units).
    QString sizeText() const
    {
        return size_label_->text();
    }

    /// Returns to the "no current document" state.
    void clear()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        rebuilding_ = false;
        size_label_->setText(noneText());
    }

  private:
    /**
     * @brief Resolves the window's current document's view (null when headless, non-mesh, or the host is not showing it).
     *
     * @return Borrowed view, or nullptr.
     */
    MeshRenderView* currentView() const
    {
        if (window_ == nullptr || document_ == nullptr) {
            return nullptr;
        }
        auto* host = window_->centralDocumentHost();
        return host != nullptr ? dynamic_cast<MeshRenderView*>(host->findView(*document_)) : nullptr;
    }

    /// Connects to the host's current-view announcements once the window has adopted its central host.
    void ensureHostConnection()
    {
        if (view_connection_.isActive() || window_ == nullptr) {
            return;
        }
        auto* host = window_->centralDocumentHost();
        if (host == nullptr) {
            return;
        }
        view_connection_ = host->currentViewChanged.connect(
          [this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs&) { rebuild(); });
    }

    /// Rebuilds rows and the size readout for the current document and rebinds view signals.
    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        disconnectViewConnections();
        ensureHostConnection();

        auto* mesh = dynamic_cast<MeshDocument*>(document_);
        auto* view = currentView();

        if (mesh == nullptr || mesh->model() == nullptr) {
            rebuilding_ = false;
            size_label_->setText(document_ == nullptr ? noneText() : notAMeshText());
            return;
        }

        model_connection_ = mesh->changed.connect([this](vn::appfw::ContentDocument&) { rebuild(); });
        if (view != nullptr) {
            selection_connection_   = view->selectionChanged.connect([this](MeshRenderView&) { syncRowSelection(); });
            visibility_connection_ = view->visibilityChanged.connect([this](MeshRenderView&) { syncVisibility(); });
        }

        const vn::models::Model& source = *mesh->model();
        std::vector<bool>        on_path(source.nodes().size(), false);
        if (!source.nodes().empty() && source.root() < source.nodes().size()) {
            addNodeRow(nullptr, source, source.root(), on_path, view);
        }
        // A freshly opened model shows its structure, not just the collapsed root row. A content edit of the same
        // document keeps the branches the user had collapsed, and newly appearing nodes start expanded.
        tree_->expandAll();
        for (QTreeWidgetItem* item : rows_) {
            if (isNodeCollapsed(modelNodeOf(item))) {
                item->setExpanded(false);
            }
        }

        const kit::ModelBounds bounds = kit::modelBounds(source);
        size_label_->setText(panelstyle::textOf(formatSize(bounds)));

        rebuilding_ = false;
        syncVisibility();
        syncRowSelection();
    }

    /**
     * @brief Recursively adds one row and its subtree; cycles are cut at the second visit (same rule as sceneFromModel).
     *
     * @param parent  Parent row; nullptr adds at the tree root.
     * @param model   Model the node belongs to.
     * @param index   Model node index to add.
     * @param on_path Nodes on the current recursion path (cycle guard).
     * @param view    Current view; nullptr renders all rows checked.
     */
    void addNodeRow(QTreeWidgetItem* parent, const vn::models::Model& model, std::uint32_t index, std::vector<bool>& on_path, const MeshRenderView* view)
    {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;

        const vn::models::Model::Node& node = model.nodes()[index];
        auto*                          item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        item->setText(0, node.name.empty() ? unnamedText() : panelstyle::textOf(node.name));
        item->setText(1, QString::number(static_cast<qulonglong>(nodeTriangles(model, node))));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setData(0, kNodeIndexRole, static_cast<uint>(index));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);

        item->setCheckState(0, visibilityState(view, index));
        rows_.push_back(item);

        for (const std::uint32_t child : node.children) {
            addNodeRow(item, model, child, on_path, view);
        }
        on_path[index] = false;
    }

    /**
     * @brief Counts the triangles one node itself draws (sum over its entries; child nodes are separate rows).
     *
     * @param model Model the node belongs to.
     * @param node  Node to count.
     * @return Triangle count.
     */
    static std::size_t nodeTriangles(const vn::models::Model& model, const vn::models::Model::Node& node)
    {
        std::size_t triangles = 0;
        for (const std::uint32_t entry_index : node.meshes) {
            if (entry_index >= model.meshes().size()) {
                continue;
            }
            const vn::models::Model::Entry& entry = model.meshes()[entry_index];
            if (entry.mesh != nullptr) {
                triangles += entry.mesh->triangleCount();
            }
        }
        return triangles;
    }

    /**
     * @brief Formats the size readout as `x × y × z` in source units; an empty model says it is empty.
     *
     * @param bounds Model bounds.
     * @return Text for the label.
     */
    static vn::String formatSize(const kit::ModelBounds& bounds)
    {
        if (bounds.empty) {
            return vn::appfw::translate("meshstudio", "— (empty)");
        }
        const vn::math::Vec3d size = bounds.size();
        const QLocale         locale;
        const QString         text =
            QStringLiteral("%1 × %2 × %3").arg(locale.toString(size.x, 'g', 6), locale.toString(size.y, 'g', 6), locale.toString(size.z, 'g', 6));
        return vn::String::fromUtf8(text.toUtf8().constData());
    }

    /// Mirrors the view's own visibility flags into the row checkboxes (after visibility changes).
    void syncVisibility()
    {
        const auto* view = currentView();
        rebuilding_      = true;
        for (QTreeWidgetItem* item : rows_) {
            const std::uint32_t index  = modelNodeOf(item);
            const Qt::CheckState state = visibilityState(view, index);
            if (item->checkState(0) != state) {
                item->setCheckState(0, state);
            }
        }
        rebuilding_ = false;
    }

    /// Mirrors the view's selected node set into tree row selection (after selection/content changes).
    void syncRowSelection()
    {
        const auto* view   = currentView();
        const auto  nodes  = view != nullptr ? view->selectedNodes() : std::span<const std::uint32_t>{};
        rebuilding_        = true;
        for (QTreeWidgetItem* item : rows_) {
            const std::uint32_t index = modelNodeOf(item);
            item->setSelected(std::find(nodes.begin(), nodes.end(), index) != nodes.end());
        }
        rebuilding_ = false;
    }

    /// Forwards the tree's selected rows to the view as one replacement node selection.
    void syncSelectionToView()
    {
        if (rebuilding_) {
            return;
        }
        auto* view = currentView();
        if (view == nullptr) {
            return;
        }
        std::vector<std::uint32_t> nodes;
        for (QTreeWidgetItem* item : rows_) {
            if (item->isSelected()) {
                nodes.push_back(modelNodeOf(item));
            }
        }
        view->selectNodes(nodes, SelectionMode::Replace);
    }

    void disconnectViewConnections()
    {
        selection_connection_.disconnect();
        visibility_connection_.disconnect();
    }

    void onItemChanged(QTreeWidgetItem* item)
    {
        if (rebuilding_ || item == nullptr) {
            return;
        }
        if (auto* view = currentView()) {
            view->setNodeVisible(modelNodeOf(item), item->checkState(0) == Qt::Checked);
        }
    }

    /// Model node index a row addresses; the one reader of the row's node-index role.
    static std::uint32_t modelNodeOf(const QTreeWidgetItem* item)
    {
        return item != nullptr ? item->data(0, kNodeIndexRole).toUInt() : 0u;
    }

    /// Check state a row shows for a node's own visibility flag.
    static Qt::CheckState visibilityState(const MeshRenderView* view, std::uint32_t index)
    {
        return view == nullptr || view->isNodeVisible(index) ? Qt::Checked : Qt::Unchecked;
    }

    /// @return Whether @p index was collapsed by the user in the shown document.
    bool isNodeCollapsed(std::uint32_t index) const
    {
        return std::find(collapsed_nodes_.begin(), collapsed_nodes_.end(), index) != collapsed_nodes_.end();
    }

    /// Records or clears one model node's collapsed flag so a same-document rebuild restores it.
    void setNodeCollapsed(std::uint32_t index, bool collapsed)
    {
        const auto found = std::find(collapsed_nodes_.begin(), collapsed_nodes_.end(), index);
        if (collapsed && found == collapsed_nodes_.end()) {
            collapsed_nodes_.push_back(index);
        }
        else if (!collapsed && found != collapsed_nodes_.end()) {
            collapsed_nodes_.erase(found);
        }
    }

    /// Frames the model node @p item names through the current view; a no-op without a view.
    void frameRow(QTreeWidgetItem* item)
    {
        if (item == nullptr) {
            return;
        }
        if (auto* view = currentView()) {
            view->frameNode(modelNodeOf(item));
        }
    }

    QTreeWidgetItem* itemAt(int row) const
    {
        return row >= 0 && row < static_cast<int>(rows_.size()) ? rows_[static_cast<std::size_t>(row)] : nullptr;
    }

  private:
    static QString noneText()
    {
        return QCoreApplication::translate("meshstudio", "— (no current document)");
    }

    static QString notAMeshText()
    {
        return QCoreApplication::translate("meshstudio", "— (not a mesh document)");
    }

    static QString unnamedText()
    {
        return QCoreApplication::translate("meshstudio", "(unnamed node)");
    }

  private:
    /// Item data role under column 0 holding the model node index a row addresses.
    static constexpr int kNodeIndexRole = Qt::UserRole;

    vn::appfw::gui::MainWindow* window_                 = nullptr;
    vn::appfw::Document*        document_               = nullptr;
    QTreeWidget*                tree_                   = nullptr;
    QLabel*                     size_label_             = nullptr;
    /// Rows in pre-order (tests and selection sync use this index).
    std::vector<QTreeWidgetItem*> rows_;
    std::vector<vn::Connection>   connections_;
    /// Subscription to the central host's current-view changes (the view is built lazily per document).
    vn::Connection view_connection_;
    /// Subscription to the current document's content changes (rebound when the document changes).
    vn::Connection model_connection_;
    /// Subscription to the current view's node-selection signal (rebound on rebuild).
    vn::Connection selection_connection_;
    /// Subscription to the current view's visibility signal (rebound on rebuild).
    vn::Connection visibility_connection_;
    /// Model node indices whose tree branches the user collapsed; cleared when the shown document changes.
    std::vector<std::uint32_t> collapsed_nodes_;
    /// Guards against itemChanged/itemClicked/expand writes generated by the panel's own rebuild.
    bool rebuilding_ = false;
    /// Product command policy filtering the row context menu; copied from the plugin at installation.
    vn::appfw::CommandPolicy command_policy_;
};

} // namespace meshstudio

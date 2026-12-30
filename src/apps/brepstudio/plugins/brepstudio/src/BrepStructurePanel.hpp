#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QAbstractItemView>
#include <QApplication>
#include <QCoreApplication>
#include <QHeaderView>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/models/Model.hpp>

#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

/**
 * @brief Structure panel: the current `brep` document's product tree, visibility and row selection mirror.
 *
 * @details
 * - Rows read the generic model's expanded node tree from the document's display projection; assembly/part kinds and
 *   body leaves come from the paired source snapshot through `AssemblyTopology` records. Each part-instance row lists
 *   its shared definition's bodies as non-checkable child rows; no second hierarchy is built or cached.
 * - Row selection and visibility are view state; the panel forwards occurrence paths and placed-body owners to
 *   `BrepRenderView` and never mutates the document. Assembly/part-row clicks select occurrence paths; body-row
 *   clicks select the placed body (`occurrence`, `PartId`, `BodyId`), so a multi-body part can export one body.
 *   Node visibility is per occurrence path, not per shared body definition.
 * - The panel owns no selection-domain switcher and no selection/domain readout: the shared status-bar mode button
 *   and selection summary own that presentation (`SelectionDomains` + `SelectionSummary`), and the view's `1`-`4`
 *   shortcuts still switch domains. The panel only mirrors the view's selection into tree row selection; multiple
 *   rows can be selected through the view's selection sets and row clicks apply the same selection mode modifiers
 *   as the view. Every host current-view announcement releases the previous view connection and rebinds the
 *   selection/visibility mirror to the current view; the subscription is also repaired on refresh, so a host adopted
 *   after the panel starts following still reaches it.
 */
class BrepStructurePanel : public vn::appfw::gui::Control {
  private:
    enum class RowKind : int
    {
        Assembly = 0,
        Part     = 1,
        Body     = 2,
    };

    struct RowInfo {
        QTreeWidgetItem*          item{ nullptr };
        RowKind                   kind{ RowKind::Assembly };
        vn::brep::OccurrencePath  path;
        vn::brep::PartId          part;
        vn::brep::BodyId          body;
    };
    static constexpr int kRowRole = Qt::UserRole;

  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Parent widget; the dock re-parents it after takeover.
     */
    explicit BrepStructurePanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        // One layout owns the panel inset; a nested layout used to stack the style's default margin on top of this
        // 8 px, leaving a much wider gap between the pane header and the tree header.
        auto* root = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(8, 8, 8, 8);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ textOf(vn::appfw::translate("brepstudio", "Part")),
                                 textOf(vn::appfw::translate("brepstudio", "Type")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        auto* header = tree_->header();
        header->setStretchLastSection(false); // the last column is a compact fact column, not spare working width
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { onItemClicked(item); });
        QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });
        clear();
    }

  public:
    /**
     * @brief Makes the panel follow a document manager's current document and resolve its view through @p window.
     *
     * @param documents Document manager to follow; borrowed and must outlive the panel.
     * @param window    Host window; borrowed and must outlive the panel.
     */
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        host_connection_.disconnect();
        ensureHostBinding();
        connections_.push_back(documents.current_changed.connect(
          [this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        setDocument(documents.current());
    }

    /**
     * @brief Displays one document (or clears the panel for null).
     *
     * @param document Document to display; borrowed.
     */
    void setDocument(vn::appfw::Document* document)
    {
        document_ = document;
        anchor_path_.reset();
        model_connection_.disconnect();
        if (auto* brep = dynamic_cast<BrepDocument*>(document_); brep != nullptr) {
            model_connection_ = brep->changed.connect([this](vn::appfw::ContentDocument&) { rebuild(); });
        }
        rebuild();
    }

  public:
    /// @return Row count in pre-order.
    int rowCount() const
    {
        return static_cast<int>(rows_.size());
    }

    /**
     * @brief Returns one row's node label.
     *
     * @param row Row index.
     * @return The label, or an empty string for an out-of-range row.
     */
    QString rowText(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /**
     * @brief Returns one row's node kind label.
     *
     * @param row Row index.
     * @return The kind text, or an empty string for an out-of-range row.
     */
    QString rowKind(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /**
     * @brief Returns whether one row's check box is checked.
     *
     * @param row Row index.
     * @return true when checked; false out of range or for a body row without a checkbox.
     */
    bool rowChecked(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->checkState(0) == Qt::Checked;
    }

    /**
     * @brief Returns whether one row is selected in the tree.
     *
     * @param row Row index.
     * @return true when selected; false out of range.
     */
    bool rowSelected(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /**
     * @brief Clicks a row through the same path as a user click.
     *
     * @param row       Row index.
     * @param modifiers Keyboard modifiers for the click; Shift selects a range from the last click anchor,
     *                  Shift+Ctrl removes that range.
     */
    void clickRow(int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            applyItemClick(item, modifiers);
        }
    }

    /**
     * @brief Toggles a row's visibility through the same path as a user check box change.
     *
     * @param row     Row index.
     * @param visible true to show, false to hide.
     */
    void toggleRow(int row, bool visible)
    {
        QTreeWidgetItem* item = itemAt(row);
        const RowInfo*   info = rowInfoForItem(item);
        if (item == nullptr || info == nullptr || info->kind == RowKind::Body) {
            return;
        }
        item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
    }

  private:
    QTreeWidgetItem* itemAt(int row) const
    {
        if (row < 0 || row >= static_cast<int>(rows_.size())) {
            return nullptr;
        }
        return rows_[static_cast<std::size_t>(row)].item;
    }

    const RowInfo* rowInfoForItem(const QTreeWidgetItem* item) const
    {
        if (item == nullptr) {
            return nullptr;
        }
        const int index = item->data(0, kRowRole).toInt();
        if (index < 0 || index >= static_cast<int>(rows_.size())) {
            return nullptr;
        }
        const RowInfo& row = rows_[static_cast<std::size_t>(index)];
        return row.item == item ? &row : nullptr;
    }

    BrepRenderView* currentView() const
    {
        if (window_ == nullptr || document_ == nullptr) {
            return nullptr;
        }
        auto* host = window_->centralDocumentHost();
        return host != nullptr ? dynamic_cast<BrepRenderView*>(host->findView(*document_)) : nullptr;
    }

    void ensureHostBinding()
    {
        if (host_connection_.isActive() || window_ == nullptr) {
            return;
        }
        vn::appfw::gui::CentralDocumentHost* host = window_->centralDocumentHost();
        if (host == nullptr) {
            return;
        }
        host_connection_ = host->currentViewChanged.connect(
          [this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs&) {
              // Refresh on every announcement, including a null "no current view" one: the host promises the
              // previous view is still alive now and destroyed after, so this is where its connection is released.
              refreshViewBinding();
          });
    }

    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();

        auto* document = dynamic_cast<BrepDocument*>(document_);
        if (document != nullptr && document->model() != nullptr) {
            const vn::models::Model&             model    = *document->model();
            const vn::brep::Assembly*            assembly = document->assembly();
            const vn::brep::TessellatedAssembly* display  = document->display();
            const vn::brep::AssemblyTopology*    topology = display != nullptr ? display->topology.get() : nullptr;
            std::vector<bool>                    on_path(model.nodes().size(), false);
            if (!model.nodes().empty() && model.root() < model.nodes().size()) {
                addNodeRow(nullptr, model, topology, model.root(), on_path, assembly);
            }
        }
        rebuilding_ = false;
        refreshViewBinding();
    }

    void refreshViewBinding()
    {
        if (rebuilding_ || tree_ == nullptr) {
            return;
        }
        ensureHostBinding();
        selection_connection_.disconnect();
        BrepRenderView* view = currentView();
        if (view != nullptr) {
            selection_connection_ = view->selectionChanged.connect([this](BrepRenderView&) { syncRowSelection(); });
        }
        rebuilding_ = true;
        for (const RowInfo& row : rows_) {
            if (row.kind != RowKind::Body) {
                row.item->setCheckState(0, view == nullptr || view->isNodeVisible(row.path) ? Qt::Checked : Qt::Unchecked);
            }
        }
        rebuilding_ = false;
        syncRowSelection();
    }

    void addNodeRow(QTreeWidgetItem* parent, const vn::models::Model& model,
                    const vn::brep::AssemblyTopology* topology, std::uint32_t index, std::vector<bool>& on_path,
                    const vn::brep::Assembly* assembly)
    {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;

        const vn::models::Model::Node& node = model.nodes()[index];
        auto*                          item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        item->setText(0, node.name.empty() ? unnamedText() : textOf(node.name));

        RowInfo row;
        row.item = item;
        row.kind = RowKind::Assembly;
        if (topology != nullptr && index < topology->nodeRecords().size()) {
            const vn::brep::AssemblyNodeRecord& record = topology->nodeRecords()[index];
            row.path = record.path;
            row.part = record.part;
            if (record.part.isValid()) {
                row.kind = RowKind::Part;
            }
        }
        item->setText(1, row.kind == RowKind::Part ? partText() : assemblyText());
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setData(0, kRowRole, static_cast<int>(rows_.size()));
        rows_.push_back(row);

        if (row.kind == RowKind::Part && assembly != nullptr) {
            const vn::rptr<const vn::brep::Part> part = assembly->part(row.part);
            if (part != nullptr) {
                for (const vn::sptr<const vn::brep::Body>& body : part->bodies()) {
                    addBodyRow(item, row.path, row.part, body);
                }
            }
        }
        for (const std::uint32_t child : node.children) {
            addNodeRow(item, model, topology, child, on_path, assembly);
        }
        on_path[index] = false;
    }

    void addBodyRow(QTreeWidgetItem* parent, const vn::brep::OccurrencePath& path, vn::brep::PartId part,
                    const vn::sptr<const vn::brep::Body>& body)
    {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, body == nullptr || body->name().empty() ? unnamedText() : textOf(body->name()));
        item->setText(1, bodyText());
        item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
        item->setData(0, kRowRole, static_cast<int>(rows_.size()));

        RowInfo row;
        row.item = item;
        row.kind = RowKind::Body;
        row.path = path;
        row.part = part;
        row.body = body != nullptr ? body->id() : vn::brep::BodyId{};
        rows_.push_back(std::move(row));
    }

    void syncRowSelection()
    {
        const auto* view = currentView();
        rebuilding_ = true;
        for (const RowInfo& row : rows_) {
            bool selected = false;
            if (view != nullptr) {
                if (row.kind == RowKind::Body) {
                    selected = view->selection().containsBody(PlacedBody{ row.path, row.part, row.body });
                }
                else {
                    selected = view->selection().containsOccurrence(row.path);
                }
            }
            row.item->setSelected(selected);
        }
        rebuilding_ = false;
    }

    void onItemClicked(QTreeWidgetItem* item)
    {
        applyItemClick(item, QApplication::keyboardModifiers());
    }

    void applyItemClick(QTreeWidgetItem* item, const Qt::KeyboardModifiers modifiers)
    {
        if (rebuilding_ || item == nullptr) {
            return;
        }
        const RowInfo* row = rowInfoForItem(item);
        if (row == nullptr) {
            return;
        }
        auto* view = currentView();
        if (view == nullptr) {
            return;
        }

        const SelectionMode mode = vn::appfw::selectionModeFor(modifiers.testFlag(Qt::ControlModifier),
                                                               modifiers.testFlag(Qt::ShiftModifier));
        if (row->kind == RowKind::Body) {
            view->selectBody(PlacedBody{ row->path, row->part, row->body }, mode);
            anchor_path_ = row->path;
            syncRowSelection();
            return;
        }

        const bool shift = modifiers.testFlag(Qt::ShiftModifier);
        if (shift && anchor_path_.has_value()) {
            int anchor_index = -1;
            int clicked_index = -1;
            for (std::size_t index = 0u; index < rows_.size(); ++index) {
                const RowInfo& candidate = rows_[index];
                if (candidate.kind != RowKind::Body && candidate.path == *anchor_path_ && anchor_index < 0) {
                    anchor_index = static_cast<int>(index);
                }
                if (candidate.item == item) {
                    clicked_index = static_cast<int>(index);
                }
            }
            if (anchor_index >= 0 && clicked_index >= 0) {
                const int first = std::min(anchor_index, clicked_index);
                const int last  = std::max(anchor_index, clicked_index);
                std::vector<vn::brep::OccurrencePath> paths;
                for (int index = first; index <= last; ++index) {
                    const RowInfo& candidate = rows_[static_cast<std::size_t>(index)];
                    if (candidate.kind == RowKind::Body) {
                        continue;
                    }
                    if (std::find(paths.begin(), paths.end(), candidate.path) == paths.end()) {
                        paths.push_back(candidate.path);
                    }
                }
                for (const vn::brep::OccurrencePath& path : paths) {
                    view->selectOccurrence(path, mode == SelectionMode::Remove ? SelectionMode::Remove
                                                                                : SelectionMode::Add);
                }
                syncRowSelection();
                return;
            }
        }

        view->selectOccurrence(row->path, mode);
        anchor_path_ = row->path;
        // QTreeWidget changes its own selection before emitting itemClicked. If the view refuses a hidden or
        // untessellated occurrence/body click, no selectionChanged fires; mirror the view's unchanged state back so
        // the tree does not show a selection the view does not hold.
        syncRowSelection();
    }

    void onItemChanged(QTreeWidgetItem* item)
    {
        if (rebuilding_ || item == nullptr) {
            return;
        }
        const RowInfo* row = rowInfoForItem(item);
        if (row == nullptr || row->kind == RowKind::Body) {
            return;
        }
        if (auto* view = currentView()) {
            view->setNodeVisible(row->path, item->checkState(0) == Qt::Checked);
        }
    }

    void clear()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        rebuilding_ = false;
    }

    static QString textOf(const vn::String& text)
    {
        return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
    }

    static QString unnamedText()
    {
        return QCoreApplication::translate("brepstudio", "(unnamed)");
    }

    static QString assemblyText()
    {
        return QCoreApplication::translate("brepstudio", "Assembly");
    }

    static QString partText()
    {
        return QCoreApplication::translate("brepstudio", "Part");
    }

    static QString bodyText()
    {
        return QCoreApplication::translate("brepstudio", "Body");
    }

  private:
    QTreeWidget*                    tree_ = nullptr;
    vn::appfw::Document*            document_ = nullptr;
    vn::appfw::gui::MainWindow*     window_ = nullptr;
    std::vector<RowInfo>            rows_;
    std::vector<vn::Connection>     connections_;
    vn::Connection                  host_connection_;
    vn::Connection                  model_connection_;
    vn::Connection                  selection_connection_;
    std::optional<vn::brep::OccurrencePath> anchor_path_;
    bool                            rebuilding_{ false };
};

} // namespace brepstudio

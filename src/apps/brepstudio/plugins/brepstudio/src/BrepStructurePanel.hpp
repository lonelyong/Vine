#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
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
 * @brief Structure panel: the current `brep` document's product tree, visibility, selection domain and readout.
 *
 * @details
 * - Rows read the generic model's expanded node tree from the document's display projection; assembly/part kinds and
 *   body leaves come from the paired source snapshot through `AssemblyTopology` records. Each part-instance row lists
 *   its shared definition's bodies as non-checkable child rows; no second hierarchy is built or cached.
 * - Row selection and visibility are view state; the panel forwards occurrence paths and placed-body owners to
 *   `BrepRenderView` and never mutates the document. Assembly/part-row clicks select occurrence paths; body-row
 *   clicks select the placed body (`occurrence`, `PartId`, `BodyId`), so a multi-body part can export one body.
 *   Node visibility is per occurrence path, not per shared body definition. The domain combo follows the view's
 *   active selection domain (Occurrence/Body/Face/Edge, UI labels Part/Body/Face/Edge) and the readout shows the
 *   single selected occurrence name or selected/total counts for occurrences, bodies, faces and edges across
 *   projected occurrences. Multiple rows can be selected through the view's selection sets; row clicks apply the
 *   same selection mode modifiers as the view.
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
        std::uint32_t             model_node{ 0 };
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
        auto* root   = new QVBoxLayout(impl<QWidget>());
        auto* layout = new QVBoxLayout();
        layout->setContentsMargins(8, 8, 8, 8);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ textOf(vn::appfw::translate("brepstudio", "Part")),
                                 textOf(vn::appfw::translate("brepstudio", "Type")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        layout->addWidget(tree_, 1);
        root->addLayout(layout);

        domain_ = new QComboBox(impl<QWidget>());
        domain_->addItem(textOf(vn::appfw::translate("brepstudio", "Part")),
                         static_cast<int>(SelectionDomain::Occurrence));
        domain_->addItem(textOf(vn::appfw::translate("brepstudio", "Face")),
                         static_cast<int>(SelectionDomain::Face));
        domain_->addItem(textOf(vn::appfw::translate("brepstudio", "Edge")),
                         static_cast<int>(SelectionDomain::Edge));
        domain_->addItem(textOf(vn::appfw::translate("brepstudio", "Body")),
                         static_cast<int>(SelectionDomain::Body));
        domain_->setToolTip(textOf(vn::appfw::translate(
          "brepstudio", "What a click selects (keys 1-4; Shift adds, Ctrl toggles, Ctrl+Shift removes)")));
        QObject::connect(domain_, QOverload<int>::of(&QComboBox::currentIndexChanged), domain_,
                         [this](int index) { onSelectionDomainChanged(index); });

        selected_label_ = new QLabel(impl<QWidget>());
        selected_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);

        auto* readout = new QWidget(impl<QWidget>());
        auto* grid    = new QGridLayout(readout);
        grid->setContentsMargins(8, 0, 8, 8);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("brepstudio", "Pick")), readout), 0, 0,
                        Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(domain_, 0, 1);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("brepstudio", "Selected")), readout), 1, 0,
                        Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(selected_label_, 1, 1);
        root->addWidget(readout, 0);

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
        model_connection_.disconnect();
        disconnectViewConnections();
        document_ = document;
        anchor_path_.reset();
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
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
        }
    }

    /// @return Selection readout label text.
    QString selectedText() const
    {
        return selected_label_->text();
    }

    /// @return Selection-domain combo current text.
    QString selectionDomainText() const
    {
        return domain_->currentText();
    }

    /**
     * @brief Selects a selection domain in the combo through the same path as a user choice.
     *
     * @param domain Target selection domain.
     */
    void setSelectionDomain(SelectionDomain domain)
    {
        const int index = domain_->findData(static_cast<int>(domain));
        if (index >= 0) {
            domain_->setCurrentIndex(index);
        }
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

    void disconnectViewConnections()
    {
        selection_connection_.disconnect();
    }

    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        model_connection_.disconnect();
        disconnectViewConnections();

        auto* document = dynamic_cast<BrepDocument*>(document_);
        if (document == nullptr || document->model() == nullptr) {
            domain_->setCurrentIndex(0);
            domain_->setEnabled(false);
            selected_label_->setText(document_ == nullptr ? noneText() : notABrepText());
            rebuilding_ = false;
            return;
        }

        auto* view = currentView();
        model_connection_ = document->changed.connect([this](vn::appfw::ContentDocument&) { rebuild(); });
        const vn::models::Model& model = *document->model();
        const auto* brep_document = dynamic_cast<const BrepDocument*>(document_);
        const vn::brep::Assembly* assembly =
          brep_document != nullptr && brep_document->assembly() != nullptr ? brep_document->assembly() : nullptr;
        const vn::brep::AssemblyTopology* topology =
          document->display() != nullptr ? document->display()->topology.get() : nullptr;
        std::vector<bool> on_path(model.nodes().size(), false);
        if (!model.nodes().empty() && model.root() < model.nodes().size()) {
            addNodeRow(nullptr, model, topology, model.root(), on_path, view, assembly);
        }
        if (view != nullptr) {
            selection_connection_ = view->selectionChanged.connect([this](BrepRenderView&) { syncSelection(); });
        }
        rebuilding_ = false;
        syncSelection();
    }

    void addNodeRow(QTreeWidgetItem* parent, const vn::models::Model& model,
                    const vn::brep::AssemblyTopology* topology, std::uint32_t index, std::vector<bool>& on_path,
                    const BrepRenderView* view, const vn::brep::Assembly* assembly)
    {
        if (index >= model.nodes().size() || on_path[index]) {
            return;
        }
        on_path[index] = true;

        const vn::models::Model::Node& node = model.nodes()[index];
        auto*                          item = parent != nullptr ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        item->setText(0, node.name.empty() ? unnamedText() : textOf(node.name));

        RowInfo row;
        row.kind       = RowKind::Assembly;
        row.model_node = index;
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
        item->setCheckState(0, view == nullptr || view->isNodeVisible(row.path) ? Qt::Checked : Qt::Unchecked);
        item->setData(0, kRowRole, static_cast<int>(rows_.size()));
        rows_.push_back(row);
        rows_.back().item = item;

        if (row.kind == RowKind::Part && assembly != nullptr) {
            const vn::rptr<const vn::brep::Part> part = assembly->part(row.part);
            if (part != nullptr) {
                for (const vn::sptr<const vn::brep::Body>& body : part->bodies()) {
                    addBodyRow(item, index, row.path, row.part, body);
                }
            }
        }
        for (const std::uint32_t child : node.children) {
            addNodeRow(item, model, topology, child, on_path, view, assembly);
        }
        on_path[index] = false;
    }

    void addBodyRow(QTreeWidgetItem* parent, std::uint32_t model_node, const vn::brep::OccurrencePath& path,
                    vn::brep::PartId part, const vn::sptr<const vn::brep::Body>& body)
    {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, body == nullptr || body->name().empty() ? unnamedText() : textOf(body->name()));
        item->setText(1, bodyText());
        item->setData(0, kRowRole, static_cast<int>(rows_.size()));

        RowInfo row;
        row.item       = item;
        row.kind       = RowKind::Body;
        row.model_node = model_node;
        row.path       = path;
        row.part       = part;
        row.body       = body != nullptr ? body->id() : vn::brep::BodyId{};
        rows_.push_back(std::move(row));
    }

    vn::String selectionText() const
    {
        const auto* view = currentView();
        if (view == nullptr) {
            return nothingSelectedText();
        }
        const BrepSelection& selection = view->selection();
        switch (view->activeSelectionDomain()) {
        case SelectionDomain::Occurrence: {
            const std::span<const vn::brep::OccurrencePath> occurrences = selection.selectedOccurrences();
            if (occurrences.empty()) {
                return nothingSelectedText();
            }
            if (occurrences.size() == 1u) {
                const auto* document = document_ != nullptr ? dynamic_cast<const BrepDocument*>(document_) : nullptr;
                if (document != nullptr && document->display() != nullptr &&
                    document->display()->topology != nullptr && document->model() != nullptr) {
                    const std::optional<std::uint32_t> model_node =
                      document->display()->topology->nodeIndex(occurrences.front());
                    if (model_node.has_value() && *model_node < document->model()->nodes().size()) {
                        const vn::String& name = document->model()->nodes()[*model_node].name;
                        return name.empty() ? vn::String::fromUtf8(unnamedText().toUtf8().constData()) : name;
                    }
                }
                return nothingSelectedText();
            }
            const auto* document = document_ != nullptr ? dynamic_cast<const BrepDocument*>(document_) : nullptr;
            const std::size_t total = document != nullptr ? document->partCount() : 0u;
            return countText(occurrences.size(), vn::appfw::translate("brepstudio", "part selected"),
                             vn::appfw::translate("brepstudio", "parts selected"), total);
        }
        case SelectionDomain::Body: {
            const std::size_t total = totalBodies();
            return countText(selection.bodyCount(), vn::appfw::translate("brepstudio", "body selected"),
                             vn::appfw::translate("brepstudio", "bodies selected"), total);
        }
        case SelectionDomain::Vertex:
        case SelectionDomain::Shell:
            return nothingSelectedText();
        case SelectionDomain::Face: {
            const std::size_t total = totalElements(ElementKind::Face);
            return countText(selection.count(ElementKind::Face),
                             vn::appfw::translate("brepstudio", "face selected"),
                             vn::appfw::translate("brepstudio", "faces selected"), total);
        }
        case SelectionDomain::Edge: {
            const std::size_t total = totalElements(ElementKind::Edge);
            return countText(selection.count(ElementKind::Edge),
                             vn::appfw::translate("brepstudio", "edge selected"),
                             vn::appfw::translate("brepstudio", "edges selected"), total);
        }
        }
        return nothingSelectedText();
    }

    std::size_t totalElements(ElementKind kind) const
    {
        const auto* document = document_ != nullptr ? dynamic_cast<const BrepDocument*>(document_) : nullptr;
        if (document == nullptr || document->assembly() == nullptr || document->display() == nullptr ||
            document->display()->topology == nullptr) {
            return 0u;
        }
        const vn::brep::Assembly&         assembly = *document->assembly();
        const vn::brep::AssemblyTopology& topology = *document->display()->topology;
        std::size_t total = 0u;
        for (const vn::brep::AssemblyNodeRecord& node : topology.nodeRecords()) {
            if (!node.part.isValid()) {
                continue;
            }
            const vn::rptr<const vn::brep::Part> part = assembly.part(node.part);
            if (part == nullptr) {
                continue;
            }
            for (const vn::sptr<const vn::brep::Body>& body : part->bodies()) {
                if (body == nullptr) {
                    continue;
                }
                total += body->topology().elementCount(kind);
            }
        }
        return total;
    }

    std::size_t totalBodies() const
    {
        const auto* document = document_ != nullptr ? dynamic_cast<const BrepDocument*>(document_) : nullptr;
        if (document == nullptr || document->assembly() == nullptr || document->display() == nullptr ||
            document->display()->topology == nullptr) {
            return 0u;
        }
        const vn::brep::Assembly&         assembly = *document->assembly();
        const vn::brep::AssemblyTopology& topology = *document->display()->topology;
        std::size_t total = 0u;
        for (const vn::brep::AssemblyNodeRecord& node : topology.nodeRecords()) {
            if (!node.part.isValid()) {
                continue;
            }
            const vn::rptr<const vn::brep::Part> part = assembly.part(node.part);
            if (part != nullptr) {
                total += part->bodies().size();
            }
        }
        return total;
    }

    static vn::String countText(std::size_t selected, const vn::String& singular, const vn::String& plural,
                                std::size_t total)
    {
        if (selected == 0u) {
            return nothingSelectedText();
        }
        const std::size_t noun_count = total > 0u ? total : selected;
        const QString     label      = textOf(noun_count == 1u ? singular : plural);
        QString           text       = QString::number(static_cast<qulonglong>(selected));
        if (total > 0u) {
            text += QStringLiteral(" / ") + QString::number(static_cast<qulonglong>(total));
        }
        text += QStringLiteral(" ") + label;
        return vn::String::fromUtf8(text.toUtf8().constData());
    }

    void syncSelection()
    {
        const auto* view = currentView();
        rebuilding_ = true;
        domain_->setEnabled(view != nullptr);
        if (view != nullptr) {
            const int index = domain_->findData(static_cast<int>(view->activeSelectionDomain()));
            if (index >= 0) {
                domain_->setCurrentIndex(index);
            }
        }
        else if (domain_->currentIndex() != 0) {
            domain_->setCurrentIndex(0);
        }
        for (const RowInfo& row : rows_) {
            bool selected = false;
            if (view != nullptr) {
                if (row.kind == RowKind::Body) {
                    selected = view->selection().containsBody(BrepBodyAddress{ row.path, row.part, row.body });
                }
                else {
                    selected = view->selection().containsOccurrence(row.path);
                }
            }
            row.item->setSelected(selected);
        }
        rebuilding_ = false;
        selected_label_->setText(textOf(selectionText()));
    }

    void onSelectionDomainChanged(int index)
    {
        if (rebuilding_ || index < 0) {
            return;
        }
        if (auto* view = currentView()) {
            view->setActiveSelectionDomain(static_cast<SelectionDomain>(domain_->itemData(index).toInt()));
        }
        else {
            syncSelection();
        }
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
            view->selectBody(BrepBodyAddress{ row->path, row->part, row->body }, mode);
            anchor_path_ = row->path;
            syncSelection();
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
                syncSelection();
                return;
            }
        }

        view->selectOccurrence(row->path, mode);
        anchor_path_ = row->path;
        syncSelection();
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
        domain_->setCurrentIndex(0);
        domain_->setEnabled(false);
        selected_label_->setText(noneText());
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

    static vn::String nothingSelectedText()
    {
        return vn::appfw::translate("brepstudio", "— (nothing selected)");
    }

    static QString noneText()
    {
        return QCoreApplication::translate("brepstudio", "— (no current document)");
    }

    static QString notABrepText()
    {
        return QCoreApplication::translate("brepstudio", "— (not a B-rep document)");
    }

  private:
    QTreeWidget*                    tree_ = nullptr;
    QComboBox*                      domain_ = nullptr;
    QLabel*                         selected_label_ = nullptr;
    vn::appfw::Document*            document_ = nullptr;
    vn::appfw::gui::MainWindow*     window_ = nullptr;
    std::vector<RowInfo>            rows_;
    std::vector<vn::Connection>     connections_;
    vn::Connection                  model_connection_;
    vn::Connection                  selection_connection_;
    std::optional<vn::brep::OccurrencePath> anchor_path_;
    bool                            rebuilding_{ false };
};

} // namespace brepstudio

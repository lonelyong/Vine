#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <QComboBox>
#include <QCoreApplication>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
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
#include <meshstudio/kit/Operations.hpp>

#include "MeshDocument.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

/**
 * @brief Structure panel: the current document's node tree (nodes, visibility, selection), size readout and pick domain.
 *
 * @details
 * - It lists the model's own node tree (names, parent/child, each node's triangle entries) instead of a second document
 *   list; the tab strip already owns the open set (`G1`). The panel builds no parallel copy of the model.
 * - The panel owns no selection, visibility or pick-domain state: that state lives in the current document's view
 *   (`MeshRenderView`). The panel is only a reader/writer: clicking a row selects that node, toggling a checkbox hides
 *   or shows its subtree, and the domain combo switches between the `Node` and `Triangle` selection domains. These
 *   actions leave the document clean because they touch no model data.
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
        auto* root   = new QVBoxLayout(impl<QWidget>());
        auto* layout = new QGridLayout();
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setHorizontalSpacing(12);
        layout->setVerticalSpacing(6);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ textOf(vn::appfw::translate("meshstudio", "Node")), textOf(vn::appfw::translate("meshstudio", "Triangles")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        selection_domain_ = new QComboBox(impl<QWidget>());
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Node")), static_cast<int>(SelectionDomain::Node));
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Triangle")), static_cast<int>(SelectionDomain::Triangle));
        selection_domain_->setToolTip(textOf(vn::appfw::translate("meshstudio", "What a click selects (keys 1-2)")));
        QObject::connect(selection_domain_, QOverload<int>::of(&QComboBox::currentIndexChanged), selection_domain_, [this](int index) { onSelectionDomainChanged(index); });

        size_label_     = new QLabel(impl<QWidget>());
        selected_label_ = new QLabel(impl<QWidget>());
        size_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);

        auto* readout = new QWidget(impl<QWidget>());
        auto* grid    = new QGridLayout(readout);
        grid->setContentsMargins(8, 0, 8, 8);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("meshstudio", "Pick")), readout), 0, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(selection_domain_, 0, 1);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("meshstudio", "Size")), readout), 1, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(size_label_, 1, 1);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("meshstudio", "Selected")), readout), 2, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(selected_label_, 2, 1);
        root->addWidget(readout, 0);

        // Row click selects that model node; checkbox toggles that node's subtree visibility. Both forward the user
        // action to the view, which owns the state (see the class note).
        QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { onItemClicked(item); });
        QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });

        clear();
    }

  public:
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
        setDocument(documents.current());
    }

    /**
     * @brief Shows one document: rebuilds the node tree and readouts; a non-mesh document says so.
     *
     * @param document Document to show; nullptr means no current document.
     */
    void setDocument(vn::appfw::Document* document)
    {
        model_connection_.disconnect();
        disconnectViewConnections();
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
     * @brief Simulates clicking @p row (selects that model node).
     *
     * @param row Row index.
     */
    void clickRow(int row)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            onItemClicked(item);
        }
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

    /// @return The size readout text (world-space box extent in source units).
    QString sizeText() const
    {
        return size_label_->text();
    }

    /// @return The selection readout text for the active selection domain.
    QString selectedText() const
    {
        return selected_label_->text();
    }

    /// @return The text currently shown in the selection-domain combo.
    QString selectionDomainText() const
    {
        return selection_domain_->currentText();
    }

    /**
     * @brief Simulates choosing a selection domain in the combo (same path as a user click).
     *
     * @param domain Target domain.
     */
    void setSelectionDomain(SelectionDomain domain)
    {
        const int index = selection_domain_->findData(static_cast<int>(domain));
        if (index >= 0) {
            selection_domain_->setCurrentIndex(index);
        }
    }

    /// Returns to the "no current document" state.
    void clear()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        selection_domain_->setCurrentIndex(0);
        selection_domain_->setEnabled(false);
        rebuilding_ = false;
        size_label_->setText(noneText());
        selected_label_->setText(noneText());
    }

  private:
    /**
     * @brief Returns the current document's view (null when headless, non-mesh, or the host is not showing it).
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

    /// Rebuilds rows and readouts for the current document and rebinds view signals.
    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        disconnectViewConnections();

        auto* mesh = dynamic_cast<MeshDocument*>(document_);
        auto* view = currentView();

        if (mesh == nullptr || mesh->model() == nullptr) {
            selection_domain_->setCurrentIndex(0);
            selection_domain_->setEnabled(false);
            rebuilding_ = false;
            size_label_->setText(document_ == nullptr ? noneText() : notAMeshText());
            selected_label_->setText(document_ == nullptr ? noneText() : notAMeshText());
            return;
        }

        model_connection_ = mesh->changed.connect([this](vn::appfw::ContentDocument&) { rebuild(); });
        if (view != nullptr) {
            selection_connection_          = view->selectionChanged.connect([this](MeshRenderView&) { syncSelection(); });
            triangle_selection_connection_ = view->triangleSelectionChanged.connect([this](MeshRenderView&) { syncSelection(); });
            selection_domain_connection_   = view->activeSelectionDomainChanged.connect([this](MeshRenderView&) { syncSelection(); });
        }

        const vn::models::Model& source = *mesh->model();
        std::vector<bool>        on_path(source.nodes().size(), false);
        if (!source.nodes().empty() && source.root() < source.nodes().size()) {
            addNodeRow(nullptr, source, source.root(), on_path, view);
        }

        const kit::ModelBounds bounds = kit::modelBounds(source);
        size_label_->setText(textOf(formatSize(bounds)));
        selected_label_->setText(textOf(selectionText(source)));

        rebuilding_ = false;
        syncSelection();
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
        item->setText(0, node.name.empty() ? unnamedText() : textOf(node.name));
        item->setText(1, QString::number(static_cast<qulonglong>(nodeTriangles(model, node))));
        item->setData(0, Qt::UserRole, static_cast<uint>(index));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);

        item->setCheckState(0, view == nullptr || view->isNodeVisible(index) ? Qt::Checked : Qt::Unchecked);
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

    /**
     * @brief Selection readout: node name or triangle count for the active selection domain, or the empty state.
     *
     * @param model Current model.
     * @return Text for the selection label.
     */
    vn::String selectionText(const vn::models::Model& model) const
    {
        const auto* view = currentView();
        if (view == nullptr) {
            return nothingSelectedText();
        }
        const auto* mesh_document = dynamic_cast<const MeshDocument*>(document_);
        switch (view->activeSelectionDomain()) {
        case SelectionDomain::Node: {
            const std::optional<std::uint32_t> node = view->selectedNode();
            if (node.has_value() && *node < model.nodes().size()) {
                const vn::String& name = model.nodes()[*node].name;
                return name.empty() ? vn::String::fromUtf8(unnamedText().toUtf8().constData()) : name;
            }
            // Ctrl+click in Node mode keeps the editing chord's triangle selection; the readout still reports it.
            return countText(view->selectedTriangles().size(),
                             vn::appfw::translate("meshstudio", "triangle selected"),
                             vn::appfw::translate("meshstudio", "triangles selected"),
                             mesh_document != nullptr ? mesh_document->triangleCount() : 0u);
        }
        case SelectionDomain::Triangle:
            return countText(view->selectedTriangles().size(),
                             vn::appfw::translate("meshstudio", "triangle selected"),
                             vn::appfw::translate("meshstudio", "triangles selected"),
                             mesh_document != nullptr ? mesh_document->triangleCount() : 0u);
        }
        return nothingSelectedText();
    }

    /**
     * @brief Formats a selected/total count with a singular/plural label; zero selected is the empty state.
     *
     * @param selected  Selected count.
     * @param singular  Translated singular label.
     * @param plural    Translated plural label.
     * @param total     Total count; 0 hides the denominator.
     * @return Text for the label.
     */
    static vn::String countText(std::size_t selected, const vn::String& singular, const vn::String& plural, std::size_t total)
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

    /// Syncs row selection and domain combo with the view (after selection, domain or content changes).
    void syncSelection()
    {
        const auto* view = currentView();
        const auto  node = view != nullptr ? view->selectedNode() : std::nullopt;
        rebuilding_      = true;
        selection_domain_->setEnabled(view != nullptr);
        if (view != nullptr) {
            const int index = selection_domain_->findData(static_cast<int>(view->activeSelectionDomain()));
            if (index >= 0) {
                selection_domain_->setCurrentIndex(index);
            }
        }
        else if (selection_domain_->currentIndex() != 0) {
            selection_domain_->setCurrentIndex(0);
        }
        for (QTreeWidgetItem* item : rows_) {
            item->setSelected(node.has_value() && item->data(0, Qt::UserRole).toUInt() == *node);
        }
        rebuilding_ = false;

        if (const auto* mesh = dynamic_cast<const MeshDocument*>(document_); mesh != nullptr && mesh->model() != nullptr) {
            selected_label_->setText(textOf(selectionText(*mesh->model())));
        }
    }

    /**
     * @brief Forwards the combo's domain choice to the current view.
     *
     * @param index New combo index.
     */
    void onSelectionDomainChanged(int index)
    {
        if (rebuilding_ || index < 0) {
            return;
        }
        auto* view = currentView();
        if (view == nullptr) {
            syncSelection();
            return;
        }
        view->setActiveSelectionDomain(static_cast<SelectionDomain>(selection_domain_->itemData(index).toInt()));
    }

    void disconnectViewConnections()
    {
        selection_connection_.disconnect();
        triangle_selection_connection_.disconnect();
        selection_domain_connection_.disconnect();
    }

    static vn::String nothingSelectedText()
    {
        return vn::appfw::translate("meshstudio", "— (nothing selected)");
    }

    void onItemClicked(QTreeWidgetItem* item)
    {
        if (rebuilding_ || item == nullptr) {
            return;
        }
        if (auto* view = currentView()) {
            view->selectNode(item->data(0, Qt::UserRole).toUInt());
        }
    }

    void onItemChanged(QTreeWidgetItem* item)
    {
        if (rebuilding_ || item == nullptr) {
            return;
        }
        if (auto* view = currentView()) {
            view->setNodeVisible(item->data(0, Qt::UserRole).toUInt(), item->checkState(0) == Qt::Checked);
        }
    }

    QTreeWidgetItem* itemAt(int row) const
    {
        return row >= 0 && row < static_cast<int>(rows_.size()) ? rows_[static_cast<std::size_t>(row)] : nullptr;
    }

  private:
    static QString textOf(const vn::String& text)
    {
        return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
    }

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
    vn::appfw::gui::MainWindow* window_                 = nullptr;
    vn::appfw::Document*        document_               = nullptr;
    QTreeWidget*                tree_                   = nullptr;
    QComboBox*                  selection_domain_       = nullptr;
    QLabel*                     size_label_             = nullptr;
    QLabel*                     selected_label_         = nullptr;
    /// Rows in pre-order (tests and selection sync use this index).
    std::vector<QTreeWidgetItem*> rows_;
    std::vector<vn::Connection>   connections_;
    /// Subscription to the current document's content changes (rebound when the document changes).
    vn::Connection model_connection_;
    /// Subscriptions to the current view's selection/domain signals (rebound on rebuild).
    vn::Connection selection_connection_;
    vn::Connection triangle_selection_connection_;
    vn::Connection selection_domain_connection_;
    /// Guards against itemChanged/itemClicked generated by the panel's own rebuild writes.
    bool rebuilding_ = false;
};

} // namespace meshstudio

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

#include "ModelDocument.hpp"
#include "ModelRenderView.hpp"

namespace meshstudio
{

/**
 * @brief 结构面板：当前文档的**节点树**（部件、显隐、当前选择）、尺寸读数与取点模式。
 *
 * 为什么是"当前文档的节点树"而不是"打开了哪些文档"：打开的集合已经有标签页那一份 UI（框架的中央区），
 * 再列一遍就是第二份列表（`G1`）。而模型自己的结构（名字、父子、每个节点画哪些 entry）一直存在、一直没人读 ——
 * 这里读的就是它，不建平行副本。
 *
 * 面板不拥有任何"选择"、"显隐"或"取点模式"的状态：那份状态住在**当前文档的视图**里（`ModelRenderView`）。
 * 面板只是它的一个读者/写入口 —— 点一行就选中那个节点，拨一行的勾就显隐那个节点，下拉框切换
 * Part / Face / Edge / Triangle 选择域并与视图的 `activeSelectionDomain()` 对齐；选择读数按当前模式显示节点名、
 * 三角形数或面/边计数。这也让文档保持干净：这些操作都不碰模型、不标脏。
 *
 * 与 `ModelInfoPanel` 一样是 header-only 的 `Control`（没有元数据、没有信号槽），GUI 用例可以直接 include 它。
 */
class ModelStructurePanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief 建面板。
     *
     * @param parent 传给内部 QWidget 的父窗口；被 dock 接管之后由 dock 重父化。
     */
    explicit ModelStructurePanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        auto* root   = new QVBoxLayout(impl<QWidget>());
        auto* layout = new QGridLayout();
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setHorizontalSpacing(12);
        layout->setVerticalSpacing(6);

        tree_ = new QTreeWidget(impl<QWidget>());
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({ textOf(vn::appfw::translate("meshstudio", "Part")), textOf(vn::appfw::translate("meshstudio", "Triangles")) });
        tree_->setRootIsDecorated(true);
        tree_->setUniformRowHeights(true);
        tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        root->addWidget(tree_, 1);

        selection_domain_ = new QComboBox(impl<QWidget>());
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Part")), static_cast<int>(SelectionDomain::Part));
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Face")), static_cast<int>(SelectionDomain::Face));
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Edge")), static_cast<int>(SelectionDomain::Edge));
        selection_domain_->addItem(textOf(vn::appfw::translate("meshstudio", "Triangle")), static_cast<int>(SelectionDomain::Triangle));
        selection_domain_->setToolTip(textOf(vn::appfw::translate("meshstudio", "What a click selects (keys 1-4)")));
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

        // 行点击 = 选中那个模型节点；勾选框 = 显隐那个节点。两者都只是把用户动作转给视图，
        // 状态由视图持有（见类注释）。
        QObject::connect(tree_, &QTreeWidget::itemClicked, tree_, [this](QTreeWidgetItem* item, int) { onItemClicked(item); });
        QObject::connect(tree_, &QTreeWidget::itemChanged, tree_, [this](QTreeWidgetItem* item, int) { onItemChanged(item); });

        clear();
    }

  public:
    /**
     * @brief 让面板跟着某个文档管理器的**当前文档**走，并从窗口里解析出当前那份视图。
     *
     * @details
     * - 视图是选择的持有者，而"当前文档 ↔ 当前视图"由中央区的主机回答：面板从窗口拿到那个主机
     *   （`MainWindow::centralDocumentHost()`），每次刷新时问它"这份文档的视图"（`findView()`），
     *   不自己存在文档里的指针，文档关掉就没有陈旧指针。
     *
     * @param documents 要跟随的管理器（借用，必须比面板活得久）。
     * @param window    宿主窗口（借用）；面板从它的停靠区找回中央区。
     */
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        connections_.push_back(
            documents.current_changed.connect([this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        setDocument(documents.current());
    }

    /**
     * @brief 显示一份文档：重建节点树与三个读数；不是模型文档时说明"不是模型文档"。
     *
     * @param document 要显示的文档；nullptr 表示没有当前文档。
     */
    void setDocument(vn::appfw::Document* document)
    {
        model_connection_.disconnect();
        disconnectViewConnections();
        document_ = document;
        rebuild();
    }

  public:
    /**
     * @brief 面板行数（按先序遍历：根在前、子在后）。
     *
     * @return 行数。
     */
    int rowCount() const
    {
        return static_cast<int>(rows_.size());
    }

    /**
     * @brief 第 @p row 行的文本（第 0 列）。
     *
     * @param row 行下标。
     * @return 该行的文本；越界时为空串。
     */
    QString rowText(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /**
     * @brief 第 @p row 行的三角形数（第 1 列）。
     *
     * @param row 行下标。
     * @return 该行的三角形数文本；越界时为空串。
     */
    QString rowTriangles(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /**
     * @brief 第 @p row 行是否带勾（该模型节点自己的可见标志）。
     *
     * @param row 行下标。
     * @return true 表示该行带勾；越界时为 false。
     */
    bool rowChecked(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr && item->checkState(0) == Qt::Checked;
    }

    /**
     * @brief 第 @p row 行是否处于选中态（= 视图当前选中的模型节点）。
     *
     * @param row 行下标。
     * @return true 表示该行被选中；越界时为 false。
     */
    bool rowSelected(int row) const
    {
        const auto* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /**
     * @brief 模拟用户点击第 @p row 行（选中那个模型节点）。
     *
     * @param row 行下标。
     */
    void clickRow(int row)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            onItemClicked(item);
        }
    }

    /**
     * @brief 模拟用户拨动第 @p row 行的勾（显隐那个模型节点）。
     *
     * @param row     行下标。
     * @param visible true 勾上（显示），false 取消勾（隐藏）。
     */
    void toggleRow(int row, bool visible)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked); // 走 itemChanged，与用户操作同一条路径
        }
    }

    /**
     * @brief 尺寸读数（模型世界空间的包围盒尺寸，源文件的单位）。
     *
     * @return 尺寸标签的文本。
     */
    QString sizeText() const
    {
        return size_label_->text();
    }

    /**
     * @brief 选择读数（按当前取点模式显示部件名、三角形数或面/边计数，或空状态）。
     *
     * @return 选择标签的文本。
     */
    QString selectedText() const
    {
        return selected_label_->text();
    }

    /**
     * @brief 取点模式下拉框当前显示的文本。
     *
     * @return 模式标签文本。
     */
    QString selectionDomainText() const
    {
        return selection_domain_->currentText();
    }

    /**
     * @brief 模拟用户在下拉框里选择一种选择域（与点击同一个处理路径）。
     *
     * @param domain 目标选择域。
     */
    void setSelectionDomain(SelectionDomain domain)
    {
        const int index = selection_domain_->findData(static_cast<int>(domain));
        if (index >= 0) {
            selection_domain_->setCurrentIndex(index);
        }
    }

    /**
     * @brief 回到"没有当前文档"的状态。
     */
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
     * @brief 当前文档的视图（没有 GUI、不是模型文档、或中央区不是这份文档的视图时为空）。
     *
     * @return 借用的视图；找不到时为 nullptr。
     */
    ModelRenderView* currentView() const
    {
        if (window_ == nullptr || document_ == nullptr) {
            return nullptr;
        }
        // 窗口拥有中央区的主机，主机回答"这份文档的视图"（视图是懒建的：还没显示过就是空）。
        auto* host = window_->centralDocumentHost();
        return host != nullptr ? dynamic_cast<ModelRenderView*>(host->findView(*document_)) : nullptr;
    }

    /**
     * @brief 按当前文档重建行树与读数（也重新接上视图的选择信号）。
     */
    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
        disconnectViewConnections();

        const bool     is_model = document_ != nullptr && document_->typeId() == vn::String(ModelDocument::kTypeId);
        ModelDocument* model    = is_model ? dynamic_cast<ModelDocument*>(document_) : nullptr;
        auto*          view     = currentView();

        if (model == nullptr || model->model() == nullptr) {
            selection_domain_->setCurrentIndex(0);
            selection_domain_->setEnabled(false);
            rebuilding_ = false;
            size_label_->setText(document_ == nullptr ? noneText() : notAModelText());
            selected_label_->setText(document_ == nullptr ? noneText() : notAModelText());
            return;
        }

        model_connection_ = model->changed.connect([this](vn::appfw::ContentDocument&) { rebuild(); });
        if (view != nullptr) {
            selection_connection_        = view->selectionChanged.connect([this](ModelRenderView&) { syncSelection(); });
            element_selection_connection_ = view->elementSelectionChanged.connect([this](ModelRenderView&) { syncSelection(); });
            triangle_selection_connection_ = view->triangleSelectionChanged.connect([this](ModelRenderView&) { syncSelection(); });
            selection_domain_connection_          = view->activeSelectionDomainChanged.connect([this](ModelRenderView&) { syncSelection(); });
        }

        const vn::models::Model& source = *model->model();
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
     * @brief 递归加一行及其子树；循环引用在第二次访问处剪断（与 `sceneFromModel` 同一条规则）。
     *
     * @param parent  父行；nullptr 表示加在树根。
     * @param model   节点所在的模型。
     * @param index   要加的模型节点索引。
     * @param on_path 当前递归路径上的节点（剪断循环引用用）。
     * @param view    当前视图；nullptr 时按"全部可见"建行。
     */
    void addNodeRow(QTreeWidgetItem* parent, const vn::models::Model& model, std::uint32_t index, std::vector<bool>& on_path, const ModelRenderView* view)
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
     * @brief 一个节点自己画的三角形数（各 entry 之和；子节点不算，它们是别的行）。
     *
     * @param model 节点所在的模型。
     * @param node  要数的节点。
     * @return 三角形数。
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
                triangles += meshTriangleCount(*entry.mesh);
            }
        }
        return triangles;
    }

    /**
     * @brief 尺寸文本：`x × y × z`（源单位）；空模型说明是空的。
     *
     * @param bounds 模型的包围盒。
     * @return 给标签用的文本。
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
     * @brief 选择读数：按当前取点模式显示部件名、三角形数或面/边计数，没选中时说明空状态。
     *
     * @param model 当前模型。
     * @return 给标签用的文本。
     */
    vn::String selectionText(const vn::models::Model& model) const
    {
        const auto* view = currentView();
        if (view == nullptr) {
            return nothingSelectedText();
        }
        const auto* model_document = dynamic_cast<const ModelDocument*>(document_);
        switch (view->activeSelectionDomain()) {
        case SelectionDomain::Part: {
            const std::optional<std::uint32_t> node = view->selectedNode();
            if (node.has_value() && *node < model.nodes().size()) {
                const vn::String& name = model.nodes()[*node].name;
                return name.empty() ? vn::String::fromUtf8(unnamedText().toUtf8().constData()) : name;
            }
            // Ctrl+click in Part mode keeps the editing chord's triangle selection; the readout still reports it.
            return countText(view->selectedTriangles().size(), u8"triangle selected", u8"triangles selected",
                             model_document != nullptr ? model_document->triangleCount() : 0u);
        }
        case SelectionDomain::Triangle:
            return countText(view->selectedTriangles().size(), u8"triangle selected", u8"triangles selected",
                             model_document != nullptr ? model_document->triangleCount() : 0u);
        case SelectionDomain::Face: {
            const auto* topology = model_document != nullptr ? model_document->topologyMap() : nullptr;
            return countText(view->elementSelection().faces().count(), u8"face selected", u8"faces selected",
                             topology != nullptr ? topology->faceCount() : 0u);
        }
        case SelectionDomain::Edge: {
            const auto* topology = model_document != nullptr ? model_document->topologyMap() : nullptr;
            return countText(view->elementSelection().edges().count(), u8"edge selected", u8"edges selected",
                             topology != nullptr ? topology->edgeCount() : 0u);
        }
        }
        return nothingSelectedText();
    }

    /**
     * @brief 选择读数里带数量的文本：`selected / total label`，没有选中时给空状态。
     *
     * @param selected  已选数量。
     * @param singular  单数标签。
     * @param plural    复数标签。
     * @param total     总数量；0 表示不显示总数。
     * @return 给标签用的文本。
     */
    static vn::String countText(std::size_t selected, const char8_t* singular, const char8_t* plural, std::size_t total)
    {
        if (selected == 0u) {
            return nothingSelectedText();
        }
        const std::size_t noun_count = total > 0u ? total : selected;
        const QString     label = textOf(vn::appfw::translate(u8"meshstudio", noun_count == 1u ? singular : plural));
        QString           text  = QString::number(static_cast<qulonglong>(selected));
        if (total > 0u) {
            text += QStringLiteral(" / ") + QString::number(static_cast<qulonglong>(total));
        }
        text += QStringLiteral(" ") + label;
        return vn::String::fromUtf8(text.toUtf8().constData());
    }

    /**
     * @brief 行的选中态跟着视图走（选择、元素选择、三角形选择、取点模式变化与重建之后）。
     */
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

        if (const auto* model = document_ != nullptr ? dynamic_cast<const ModelDocument*>(document_) : nullptr; model != nullptr && model->model() != nullptr) {
            selected_label_->setText(textOf(selectionText(*model->model())));
        }
    }

    /**
     * @brief 把下拉框的选择转给当前视图。
     *
     * @param index 下拉框新索引。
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
        element_selection_connection_.disconnect();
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

    static QString notAModelText()
    {
        return QCoreApplication::translate("meshstudio", "— (not a model document)");
    }

    static QString unnamedText()
    {
        return QCoreApplication::translate("meshstudio", "(unnamed part)");
    }

  private:
    vn::appfw::gui::MainWindow* window_         = nullptr;
    vn::appfw::Document*        document_       = nullptr;
    QTreeWidget*                tree_           = nullptr;
    QComboBox*                  selection_domain_      = nullptr;
    QLabel*                     size_label_     = nullptr;
    QLabel*                     selected_label_ = nullptr;
    /// 先序排好的行（测试与同步都按它下标访问）。
    std::vector<QTreeWidgetItem*> rows_;
    std::vector<vn::Connection>   connections_;
    /// 当前文档内容变更的订阅（换文档时重绑）。
    vn::Connection model_connection_;
    /// 视图状态信号的订阅（换文档/换视图时重绑）。
    vn::Connection selection_connection_;
    vn::Connection element_selection_connection_;
    vn::Connection triangle_selection_connection_;
    vn::Connection selection_domain_connection_;
    /// 重建期间挡掉 itemChanged / itemClicked：那是面板自己在写控件，不是用户在操作。
    bool rebuilding_ = false;
};

} // namespace meshstudio

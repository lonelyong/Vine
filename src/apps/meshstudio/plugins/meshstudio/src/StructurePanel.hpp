#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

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
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

#include "ModelRenderView.hpp"

namespace vn::meshstudio
{

/**
 * @brief 结构面板：当前文档的**节点树**（部件、显隐、当前选择），以及模型的尺寸读数。
 *
 * 为什么是"当前文档的节点树"而不是"打开了哪些文档"：打开的集合已经有标签页那一份 UI（框架的中央区），
 * 再列一遍就是第二份列表（`G1`）。而模型自己的结构（名字、父子、每个节点画哪些 entry）一直存在、一直没人读 ——
 * 这里读的就是它，不建平行副本。
 *
 * 面板不拥有任何"选择"或"显隐"的状态：那份状态住在**当前文档的视图**里（`ModelRenderView`，按模型索引存，
 * 重建后仍然有效）。面板只是它的一个读者/写入口 —— 点一行就选中那个节点，拨一行的勾就显隐那个节点。
 * 这也让文档保持干净：选中与显隐都不碰模型、不标脏。
 *
 * 与 `ModelInfoPanel` 一样是 header-only 的 `Control`（没有元数据、没有信号槽），GUI 用例可以直接 include 它。
 */
class StructurePanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief 建面板。
     *
     * @param parent 传给内部 QWidget 的父窗口；被 dock 接管之后由 dock 重父化。
     */
    explicit StructurePanel(QWidget* parent = nullptr)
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

        size_label_     = new QLabel(impl<QWidget>());
        selected_label_ = new QLabel(impl<QWidget>());
        size_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        selected_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);

        auto* readout = new QWidget(impl<QWidget>());
        auto* grid    = new QGridLayout(readout);
        grid->setContentsMargins(8, 0, 8, 8);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(6);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("meshstudio", "Size")), readout), 0, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(size_label_, 0, 1);
        grid->addWidget(new QLabel(textOf(vn::appfw::translate("meshstudio", "Selected")), readout), 1, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(selected_label_, 1, 1);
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
     * - 视图是选择的持有者，而"当前文档 ↔ 当前视图"由中央区回答（`CentralDocumentHost::currentView()`）：
     *   面板不自己存在文档里的指针，每次刷新时解析，文档关掉就没有陈旧指针。
     *
     * @param documents 要跟随的管理器（借用，必须比面板活得久）。
     * @param window    宿主窗口（借用）；面板从它的停靠区找回中央区。
     */
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        connections_.push_back(
            documents.currentChanged.connect([this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        setDocument(documents.current());
    }

    /**
     * @brief 显示一份文档：重建节点树与两个读数；不是模型文档时说明"不是模型文档"。
     *
     * @param document 要显示的文档；nullptr 表示没有当前文档。
     */
    void setDocument(vn::appfw::Document* document)
    {
        model_connection_.disconnect();
        selection_connection_.disconnect();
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
     * @brief 选择读数（当前选中部件的名字，或空状态）。
     *
     * @return 选择标签的文本。
     */
    QString selectedText() const
    {
        return selected_label_->text();
    }

    /**
     * @brief 回到"没有当前文档"的状态。
     */
    void clear()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();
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
        auto* docks = window_->dockPanelManager();
        auto* host  = docks != nullptr ? dynamic_cast<vn::appfw::gui::CentralDocumentHost*>(docks->centralWidget()) : nullptr;
        auto* view  = host != nullptr ? dynamic_cast<ModelRenderView*>(host->currentView()) : nullptr;
        if (view == nullptr || &view->document() != document_) {
            return nullptr; // 中央区显示的是别的文档：这份面板说的不是它，不拿别的视图当自己的。
        }
        return view;
    }

    /**
     * @brief 按当前文档重建行树与读数（也重新接上视图的选择信号）。
     */
    void rebuild()
    {
        rebuilding_ = true;
        tree_->clear();
        rows_.clear();

        const bool     is_model = document_ != nullptr && document_->typeId() == vn::String(ModelDocument::kTypeId);
        ModelDocument* model    = is_model ? dynamic_cast<ModelDocument*>(document_) : nullptr;
        auto*          view     = currentView();

        if (model == nullptr || model->model() == nullptr) {
            rebuilding_ = false;
            size_label_->setText(document_ == nullptr ? noneText() : notAModelText());
            selected_label_->setText(document_ == nullptr ? noneText() : notAModelText());
            return;
        }

        selection_connection_.disconnect();
        model_connection_ = model->changed.connect([this](ModelDocument&) { rebuild(); });
        if (view != nullptr) {
            selection_connection_ = view->selectionChanged.connect([this](ModelRenderView&) { syncSelection(); });
        }

        const vn::models::Model& source = *model->model();
        std::vector<bool>        on_path(source.nodes().size(), false);
        if (!source.nodes().empty() && source.root() < source.nodes().size()) {
            addNodeRow(nullptr, source, source.root(), on_path, view);
        }

        const ops::ModelBounds bounds = ops::modelBounds(source);
        size_label_->setText(textOf(formatSize(bounds)));
        selected_label_->setText(textOf(selectedName(source)));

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
    static vn::String formatSize(const ops::ModelBounds& bounds)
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
     * @brief 选择读数：选中节点的名字（没有名字时说"未命名"），没选中时说明空状态。
     *
     * @param model 当前模型。
     * @return 给标签用的文本。
     */
    vn::String selectedName(const vn::models::Model& model) const
    {
        const auto* view = currentView();
        const auto  node = view != nullptr ? view->selectedNode() : std::nullopt;
        if (!node.has_value() || *node >= model.nodes().size()) {
            return vn::appfw::translate("meshstudio", "— (nothing selected)");
        }
        const vn::String& name = model.nodes()[*node].name;
        return name.empty() ? vn::String::fromUtf8(unnamedText().toUtf8().constData()) : name;
    }

    /**
     * @brief 行的选中态跟着视图走（选择变化信号、以及每次重建之后）。
     */
    void syncSelection()
    {
        const auto* view = currentView();
        const auto  node = view != nullptr ? view->selectedNode() : std::nullopt;
        rebuilding_      = true;
        for (QTreeWidgetItem* item : rows_) {
            item->setSelected(node.has_value() && item->data(0, Qt::UserRole).toUInt() == *node);
        }
        rebuilding_ = false;

        if (const auto* model = document_ != nullptr ? dynamic_cast<const ModelDocument*>(document_) : nullptr; model != nullptr && model->model() != nullptr) {
            selected_label_->setText(textOf(selectedName(*model->model())));
        }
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
    QLabel*                     size_label_     = nullptr;
    QLabel*                     selected_label_ = nullptr;
    /// 先序排好的行（测试与同步都按它下标访问）。
    std::vector<QTreeWidgetItem*> rows_;
    std::vector<vn::Connection>   connections_;
    /// 当前文档内容变更的订阅（换文档时重绑）。
    vn::Connection model_connection_;
    /// 视图选择变化的订阅（换文档/换视图时重绑）。
    vn::Connection selection_connection_;
    /// 重建期间挡掉 itemChanged / itemClicked：那是面板自己在写控件，不是用户在操作。
    bool rebuilding_ = false;
};

} // namespace vn::meshstudio

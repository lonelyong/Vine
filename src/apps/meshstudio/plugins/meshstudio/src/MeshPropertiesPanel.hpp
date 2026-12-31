#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <QCoreApplication>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

#include <meshstudio/kit/Operations.hpp>

#include "MeshDocument.hpp"
#include "MeshPanelStyle.hpp"
#include "MeshProperties.hpp"
#include "MeshRenderView.hpp"

namespace meshstudio
{

/**
 * @brief Properties panel: the current selection, node name editor, transform and mesh entries.
 *
 * @details
 * - A thin presentation adapter over `describeSelection()`; it owns no selection state and holds no document/view
 *   pointer beyond the current resolved view subscription. It follows the current document, the host's current view
 *   and the view's selection signals.
 * - The layout is a scrollable sheet of sections: a `Selection` header, an inline `Name` editor for a single node,
 *   then `Transform` and `Entries` blocks built from widgets (a monospaced 4x4 matrix and one block per entry) or a
 *   per-node summary for a multi-node selection. The scroll area keeps long entry lists and narrow dock widths
 *   usable and returns to the top when the selection identity changes; an empty document explains itself instead of
 *   offering an empty sheet. The `Name` field carries no clear affordance because an empty name is not a rename.
 * - A single selected node exposes an editable name field. Finishing an edit dispatches `rename_node` synchronously
 *   through the application's command manager; Escape restores the shown name, and a refusal refreshes the field
 *   from the document. Panel actions therefore use the same command path as scripts and the console (`G1`, `G6`).
 */
class MeshPropertiesPanel : public vn::appfw::gui::Control {
  public:
    explicit MeshPropertiesPanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        auto* root = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(0, 0, 0, 0);

        scroll_ = new QScrollArea(impl<QWidget>());
        scroll_->setWidgetResizable(true);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

        auto* content = new QWidget(scroll_);
        auto* layout  = new QVBoxLayout(content);
        layout->setContentsMargins(10, 10, 10, 10);
        layout->setSpacing(6);

        layout->addWidget(panelstyle::captionLabel(panelstyle::textOf(vn::appfw::translate("meshstudio", "Selection")), content));
        selection_label_ = new QLabel(content);
        selection_label_->setWordWrap(true);
        selection_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        QFont selection_font = selection_label_->font();
        selection_font.setBold(true);
        selection_label_->setFont(selection_font);
        layout->addWidget(selection_label_);

        name_block_ = new QWidget(content);
        auto* name_layout = new QVBoxLayout(name_block_);
        name_layout->setContentsMargins(0, 2, 0, 2);
        name_layout->setSpacing(3);
        name_caption_ = panelstyle::captionLabel(panelstyle::textOf(vn::appfw::translate("meshstudio", "Name")), name_block_);
        name_edit_    = new QLineEdit(name_block_);
        name_edit_->setPlaceholderText(panelstyle::textOf(vn::appfw::translate("meshstudio", "(unnamed node)")));
        name_layout->addWidget(name_caption_);
        name_layout->addWidget(name_edit_);
        layout->addWidget(name_block_);
        QObject::connect(name_edit_, &QLineEdit::editingFinished, name_edit_, [this]() { commitName(); });

        // Escape restores the shown name and leaves the field; because the text is the baseline again,
        // editingFinished's commit is a no-op.
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), name_edit_);
        escape->setContext(Qt::WidgetShortcut);
        QObject::connect(escape, &QShortcut::activated, name_edit_, [this]() {
            if (name_editable_.has_value()) {
                name_edit_->setText(panelstyle::textOf(baseline_name_));
            }
            name_edit_->clearFocus();
        });

        details_widget_ = new QWidget(content);
        details_layout_ = new QVBoxLayout(details_widget_);
        details_layout_->setContentsMargins(0, 0, 0, 0);
        details_layout_->setSpacing(6);
        layout->addWidget(details_widget_);
        layout->addStretch(1);

        scroll_->setWidget(content);
        root->addWidget(scroll_);
        clear();
    }

  public:
    /// Makes the panel follow the current document and its view in @p window.
    void follow(vn::appfw::DocumentManager& documents, vn::appfw::gui::MainWindow& window)
    {
        window_ = &window;
        connections_.push_back(
          documents.current_changed.connect([this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        // The view is built lazily per document and the window names its host only when the first document is shown:
        // connect on current-view changes once the host exists, and retry on document/view refreshes.
        ensureHostConnection();
        setDocument(documents.current());
    }

    /// Shows one document (nullptr = no current document).
    void setDocument(vn::appfw::Document* document)
    {
        document_connection_.disconnect();
        disconnectView();
        ensureHostConnection();
        document_ = document;
        if (auto* mesh = dynamic_cast<MeshDocument*>(document); mesh != nullptr) {
            document_connection_ = mesh->changed.connect([this](vn::appfw::ContentDocument&) { refresh(); });
        }
        refresh();
    }

    /// Returns to the empty state.
    void clear()
    {
        refreshing_ = true;
        selection_label_->setText(panelstyle::textOf(vn::appfw::translate("meshstudio", "— (no selection)")));
        name_editable_.reset();
        baseline_name_ = {};
        name_edit_->clear();
        name_block_->setVisible(false);
        clearDetails();
        details_text_.clear();
        appendHint(panelstyle::textOf(vn::appfw::translate("meshstudio", "Open a mesh document to inspect its properties.")),
                   details_text_);
        resetSelectionKey(nullptr, MeshPropertiesView::SelectionKind::None, {});
        resetScrollToTop();
        refreshing_ = false;
    }

    /// @return The selection line text (for tests).
    QString selectionText() const
    {
        return selection_label_->text();
    }

    /// @return The editable name field text (for tests).
    QString nameText() const
    {
        return name_edit_->text();
    }

    /// @return Whether the name field is currently offered (exactly one node selected).
    bool nameEditable() const noexcept
    {
        return name_editable_.has_value();
    }

    /// @return The node/entry details text (for tests).
    QString detailsText() const
    {
        return details_text_;
    }

    /**
     * @brief Renames the single selected node through the `rename_node` command (test/UI entry).
     *
     * @param name New node name as typed in the field.
     */
    void renameSelectedNode(const QString& name)
    {
        name_edit_->setText(name);
        commitName();
    }

  private:
    MeshRenderView* currentView() const
    {
        if (window_ == nullptr || document_ == nullptr) {
            return nullptr;
        }
        auto* host = window_->centralDocumentHost();
        return host != nullptr ? dynamic_cast<MeshRenderView*>(host->findView(*document_)) : nullptr;
    }

    void disconnectView()
    {
        selection_connection_.disconnect();
        triangle_connection_.disconnect();
        view_connected_ = nullptr;
    }

    void ensureHostConnection()
    {
        if (view_change_connection_.isActive() || window_ == nullptr) {
            return;
        }
        auto* host = window_->centralDocumentHost();
        if (host == nullptr) {
            return;
        }
        view_change_connection_ = host->currentViewChanged.connect(
          [this](vn::appfw::gui::CentralDocumentHost&, vn::appfw::gui::CurrentViewEventArgs&) { refresh(); });
    }

    void refresh()
    {
        ensureHostConnection();
        auto* mesh = dynamic_cast<MeshDocument*>(document_);
        if (mesh == nullptr || mesh->model() == nullptr) {
            disconnectView();
            clear();
            return;
        }
        auto* view = currentView();
        if (view_connected_ != view) {
            disconnectView();
            view_connected_ = view;
            if (view != nullptr) {
                selection_connection_ = view->selectionChanged.connect([this](MeshRenderView&) { refresh(); });
                triangle_connection_  = view->triangleSelectionChanged.connect([this](MeshRenderView&) { refresh(); });
            }
        }

        const std::span<const std::uint32_t> selected_nodes =
          view != nullptr ? view->selectedNodes() : std::span<const std::uint32_t>{};
        const std::span<const kit::TriangleRef> selected_triangles =
          view != nullptr ? view->selectedTriangles() : std::span<const kit::TriangleRef>{};
        const MeshPropertiesView properties = describeSelection(*mesh, selected_nodes, selected_triangles);
        std::vector<std::uint32_t> node_indices;
        node_indices.reserve(properties.nodes.size());
        for (const MeshNodeProperties& node : properties.nodes) {
            node_indices.push_back(node.node_index);
        }
        const bool selection_changed =
          document_ != last_document_ || properties.kind != last_kind_ || node_indices != last_node_indices_ ||
          (properties.kind == MeshPropertiesView::SelectionKind::Triangles &&
           properties.selected_triangles != last_selected_triangles_);
        refreshing_ = true;
        clearDetails();
        QString detail_text;
        if (properties.kind == MeshPropertiesView::SelectionKind::Nodes) {
            if (properties.singleNode()) {
                const MeshNodeProperties& node = properties.nodes.front();
                selection_label_->setText(node.name.empty() ? panelstyle::textOf(vn::appfw::translate("meshstudio", "(unnamed node)"))
                                                            : panelstyle::textOf(node.name));
                name_editable_ = node.node_index;
                baseline_name_ = node.name;
                name_edit_->setText(panelstyle::textOf(node.name));
                name_block_->setVisible(true);
                buildSingleNode(node, detail_text);
            }
            else {
                selection_label_->setText(countText(properties.nodes.size(),
                                                    vn::appfw::translate("meshstudio", "%1 node"),
                                                    vn::appfw::translate("meshstudio", "%1 nodes")));
                hideNameEditor();
                buildNodeList(properties.nodes, detail_text);
            }
        }
        else if (properties.kind == MeshPropertiesView::SelectionKind::Triangles) {
            selection_label_->setText(view != nullptr ? panelstyle::textOf(view->selectionSummary()) : QString());
            hideNameEditor();
            appendHint(panelstyle::textOf(vn::appfw::translate("meshstudio", "Select a node to inspect its transform and entries.")),
                       detail_text);
        }
        else {
            selection_label_->setText(panelstyle::textOf(vn::appfw::translate("meshstudio", "— (no selection)")));
            hideNameEditor();
            appendHint(panelstyle::textOf(vn::appfw::translate("meshstudio", "Select a node or triangles in the view.")), detail_text);
        }
        details_text_ = detail_text;
        resetSelectionKey(document_, properties.kind, std::move(node_indices), properties.selected_triangles);
        if (selection_changed) {
            resetScrollToTop();
        }
        refreshing_ = false;
    }

    void resetSelectionKey(const vn::appfw::Document* document, MeshPropertiesView::SelectionKind kind,
                           std::vector<std::uint32_t> node_indices, std::size_t selected_triangles = 0u)
    {
        last_document_          = document;
        last_kind_              = kind;
        last_node_indices_      = std::move(node_indices);
        last_selected_triangles_ = selected_triangles;
    }

    void resetScrollToTop()
    {
        if (scroll_ != nullptr && scroll_->verticalScrollBar() != nullptr) {
            scroll_->verticalScrollBar()->setValue(0);
        }
    }

    void hideNameEditor()
    {
        name_editable_.reset();
        baseline_name_ = {};
        name_edit_->clear();
        name_block_->setVisible(false);
    }

    void commitName()
    {
        if (refreshing_ || !name_editable_.has_value()) {
            return;
        }
        const QString text = name_edit_->text();
        if (text == panelstyle::textOf(baseline_name_)) {
            return;
        }
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty() || trimmed == panelstyle::textOf(baseline_name_)) {
            refresh(); // an empty or whitespace-only edit is not a rename; put the shown name back
            return;
        }
        const vn::String name = vn::String::fromUtf8(trimmed.toUtf8().constData());
        const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues({
          { vn::String(u8"node"), vn::appfw::CommandValue(static_cast<int>(*name_editable_)) },
          { vn::String(u8"name"), vn::appfw::CommandValue(name) },
        });
        if (!runEdit(vn::String(u8"rename_node"), arguments)) {
            refresh(); // the definition still holds the old name, so the field must show it
        }
    }

    bool runEdit(const vn::String& command, const vn::appfw::CommandArguments& arguments)
    {
        auto* app      = vn::appfw::Application::current();
        auto* commands = app != nullptr ? app->commandManager() : nullptr;
        if (commands == nullptr || window_ == nullptr) {
            return false;
        }
        const vn::appfw::CommandResult result =
          commands->executeCommandAndWait(command, arguments, vn::appfw::gui::resolveCommandTarget(window_));
        if (!result.succeeded()) {
            if (app->userIO() != nullptr && !result.message().empty()) {
                app->userIO()->putString(result.message());
            }
            return false;
        }
        return true;
    }

    /// Deletes every widget currently in the details area.
    void clearDetails()
    {
        while (QLayoutItem* item = details_layout_->takeAt(0)) {
            if (QWidget* widget = item->widget(); widget != nullptr) {
                delete widget;
            }
            delete item;
        }
    }

    /// Adds a muted hint line to the details area and the plain details text.
    void appendHint(const QString& hint, QString& plain)
    {
        auto* label = new QLabel(hint, details_widget_);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        panelstyle::setSecondary(label);
        details_layout_->addWidget(label);
        if (!plain.isEmpty()) {
            plain += QLatin1Char('\n');
        }
        plain += hint;
    }

    /// Adds a bold section heading and records it in the plain details text.
    void appendSection(const QString& title, QString& plain)
    {
        if (!plain.isEmpty()) {
            plain += QLatin1Char('\n');
        }
        details_layout_->addWidget(panelstyle::sectionLabel(title, details_widget_));
        plain += title;
    }

    /// Builds the single-node details: a monospaced transform matrix, then one block per entry.
    void buildSingleNode(const MeshNodeProperties& node, QString& plain)
    {
        appendSection(panelstyle::textOf(vn::appfw::translate("meshstudio", "Transform")), plain);

        auto* grid_widget = new QWidget(details_widget_);
        auto* grid        = new QGridLayout(grid_widget);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(6);
        grid->setVerticalSpacing(2);

        QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (mono.pointSizeF() > 0.0) {
            mono.setPointSizeF(std::max(7.0, mono.pointSizeF() - 1.0));
        }
        const QLocale locale;
        for (std::size_t row = 0; row < 4u; ++row) {
            QStringList values;
            for (std::size_t column = 0; column < 4u; ++column) {
                double value = node.transform.element(row, column);
                if (value == 0.0) {
                    value = 0.0; // normalize -0
                }
                const QString text = locale.toString(value, 'g', 4);
                values << text;
                auto* cell = new QLabel(text, grid_widget);
                cell->setFont(mono);
                cell->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                cell->setTextInteractionFlags(Qt::TextSelectableByMouse);
                grid->addWidget(cell, static_cast<int>(row), static_cast<int>(column));
                grid->setColumnStretch(static_cast<int>(column), 1);
            }
            plain += QLatin1Char('\n') + values.join(QStringLiteral("  "));
        }
        details_layout_->addWidget(grid_widget);

        appendSection(entryCountTitle(node.entries.size()), plain);
        bool first_entry = true;
        for (const MeshEntryProperties& entry : node.entries) {
            if (!first_entry) {
                details_layout_->addWidget(panelstyle::divider(details_widget_));
            }
            first_entry = false;
            appendEntry(entry, plain);
        }
    }

    /// Builds the multi-node details: one name and entry/triangle summary per selected node.
    void buildNodeList(const std::vector<MeshNodeProperties>& nodes, QString& plain)
    {
        for (std::size_t index = 0; index < nodes.size(); ++index) {
            if (index > 0u) {
                plain += QStringLiteral("\n\n");
                auto* gap = new QWidget(details_widget_);
                gap->setFixedHeight(2);
                details_layout_->addWidget(gap);
            }
            const MeshNodeProperties& node = nodes[index];
            const QString             name =
              node.name.empty() ? panelstyle::textOf(vn::appfw::translate("meshstudio", "(unnamed node)")) : panelstyle::textOf(node.name);
            QLabel* name_label = new QLabel(name, details_widget_);
            name_label->setWordWrap(true);
            QFont name_font = name_label->font();
            name_font.setBold(true);
            name_label->setFont(name_font);
            details_layout_->addWidget(name_label);

            std::size_t triangles = 0;
            for (const MeshEntryProperties& entry : node.entries) {
                triangles += entry.triangles;
            }
            const QString summary = QStringLiteral("%1: %2  %3: %4")
                                      .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Entries")))
                                      .arg(static_cast<qulonglong>(node.entries.size()))
                                      .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Triangles")))
                                      .arg(static_cast<qulonglong>(triangles));
            auto* summary_label = panelstyle::captionLabel(summary, details_widget_);
            summary_label->setWordWrap(true);
            summary_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
            details_layout_->addWidget(summary_label);

            plain += name + QLatin1Char('\n') + summary;
        }
    }

    /// Appends one entry block: mesh and material names, geometry counts and channel facts.
    void appendEntry(const MeshEntryProperties& entry, QString& plain)
    {
        auto* block  = new QWidget(details_widget_);
        auto* layout = new QVBoxLayout(block);
        layout->setContentsMargins(0, 4, 0, 2);
        layout->setSpacing(2);

        const QString mesh_name =
          entry.mesh_name.empty() ? panelstyle::textOf(vn::appfw::translate("meshstudio", "(unnamed mesh)")) : panelstyle::textOf(entry.mesh_name);
        const QString material_name =
          entry.material_name.empty() ? panelstyle::textOf(vn::appfw::translate("meshstudio", "(no material)"))
                                      : panelstyle::textOf(entry.material_name);

        auto* mesh_label = new QLabel(mesh_name, block);
        mesh_label->setWordWrap(true);
        QFont mesh_font = mesh_label->font();
        mesh_font.setBold(true);
        mesh_label->setFont(mesh_font);
        layout->addWidget(mesh_label);

        auto* material_label = panelstyle::captionLabel(material_name, block);
        material_label->setWordWrap(true);
        layout->addWidget(material_label);

        const QString counts = QStringLiteral("%1: %2  %3: %4")
                                 .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Vertices")))
                                 .arg(static_cast<qulonglong>(entry.vertices))
                                 .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Triangles")))
                                 .arg(static_cast<qulonglong>(entry.triangles));
        auto* counts_label = new QLabel(counts, block);
        counts_label->setWordWrap(true);
        counts_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(counts_label);

        const QString channels = QStringLiteral("%1: %2 %3  UV %4  %5 %6")
                                   .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Channels")))
                                   .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "normals")))
                                   .arg(entry.has_normals ? QStringLiteral("✓") : QStringLiteral("—"))
                                   .arg(entry.has_texcoords ? QStringLiteral("✓") : QStringLiteral("—"))
                                   .arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "colors")))
                                   .arg(entry.has_colors ? QStringLiteral("✓") : QStringLiteral("—"));
        auto* channels_label = panelstyle::captionLabel(channels, block);
        channels_label->setWordWrap(true);
        layout->addWidget(channels_label);

        details_layout_->addWidget(block);

        plain += QLatin1Char('\n') + mesh_name + QStringLiteral(" · ") + material_name + QLatin1Char('\n') +
                 QStringLiteral("  ") + counts + QLatin1Char('\n') + QStringLiteral("  ") + channels;
    }

    static QString entryCountTitle(const std::size_t count)
    {
        return QStringLiteral("%1: %2").arg(panelstyle::textOf(vn::appfw::translate("meshstudio", "Entries"))).arg(static_cast<qulonglong>(count));
    }

    static QString countText(std::size_t count, const vn::String& singular, const vn::String& plural)
    {
        return panelstyle::textOf(count == 1u ? singular : plural).arg(static_cast<qulonglong>(count));
    }

  private:
    vn::appfw::gui::MainWindow* window_{ nullptr };
    vn::appfw::Document*        document_{ nullptr };
    QScrollArea*                scroll_{ nullptr };
    QLabel*                     selection_label_{ nullptr };
    QWidget*                    name_block_{ nullptr };
    QLabel*                     name_caption_{ nullptr };
    QLineEdit*                  name_edit_{ nullptr };
    QWidget*                    details_widget_{ nullptr };
    QVBoxLayout*                details_layout_{ nullptr };
    /// Plain rendering of the current details block; kept for tests and accessible text.
    QString                     details_text_;
    /// Node index the name editor writes to; empty when the editor is not offered.
    std::optional<std::uint32_t> name_editable_;
    /// The node's name as the document currently states it (the field's baseline).
    vn::String                  baseline_name_;
    /// Guards refresh writes against the editingFinished commit path.
    bool                        refreshing_{ false };
    /// Selection identity last rendered; a change returns the sheet to the top.
    const vn::appfw::Document*     last_document_{ nullptr };
    MeshPropertiesView::SelectionKind last_kind_{ MeshPropertiesView::SelectionKind::None };
    std::vector<std::uint32_t>  last_node_indices_;
    std::size_t                 last_selected_triangles_{ 0 };
    std::vector<vn::Connection> connections_;
    vn::Connection              view_change_connection_;
    vn::Connection              document_connection_;
    vn::Connection              selection_connection_;
    vn::Connection              triangle_connection_;
    MeshRenderView*             view_connected_{ nullptr };
};

} // namespace meshstudio

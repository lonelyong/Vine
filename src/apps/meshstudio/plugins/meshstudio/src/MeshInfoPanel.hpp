#pragma once

#include <vector>

#include <QCoreApplication>
#include <QGridLayout>
#include <QLabel>
#include <QString>
#include <QWidget>

#include <vine/Events.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Control.hpp>

#include "MeshDocument.hpp"

namespace meshstudio
{

/**
 * @brief Mesh information panel: the current document's type, title, vertices, triangles and mesh count.
 *
 * @details
 * - It is a `Control` (appfw's UIElement wrapper), not a bare QWidget, because a dock panel takes a UIElement. The
 *   class is header-only with no metadata or signals, so GUI suites can include and drive it without loading the
 *   plugin.
 * - It follows the current document itself through `followDocumentManager()`: the panel touches only its own
 *   widgets and owns no document or view state. A non-mesh document still shows its type and title and says so for
 *   the counts instead of pretending they are zero.
 * - "Meshes" is the model's entry count (a mesh plus its material), not a structural node count; see `MeshDocument`.
 */
class MeshInfoPanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Parent for the internal QWidget; the dock re-parents it when it takes ownership.
     */
    explicit MeshInfoPanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        auto* root   = impl<QWidget>();
        auto* layout = new QGridLayout(root);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setHorizontalSpacing(12);
        layout->setVerticalSpacing(6);

        type_label_      = new QLabel(root);
        title_label_     = new QLabel(root);
        vertices_label_  = new QLabel(root);
        triangles_label_ = new QLabel(root);
        meshes_label_    = new QLabel(root);

        int row = 0;
        addRow(root, layout, row, vn::appfw::translate("meshstudio", "Type"), type_label_);
        addRow(root, layout, row, vn::appfw::translate("meshstudio", "Title"), title_label_);
        addRow(root, layout, row, vn::appfw::translate("meshstudio", "Vertices"), vertices_label_);
        addRow(root, layout, row, vn::appfw::translate("meshstudio", "Triangles"), triangles_label_);
        addRow(root, layout, row, vn::appfw::translate("meshstudio", "Meshes"), meshes_label_);
        layout->setRowStretch(row, 1);

        clear();
    }

  public:
    /**
     * @brief Makes the panel follow a document manager's current document.
     *
     * Only `current_changed` is connected: opening does not change the selection, and closing the current document
     * emits `current_changed(nullptr)` first. Connections are RAII, so destroying the panel disconnects it.
     *
     * @param documents Manager to follow; borrowed and must outlive the panel.
     */
    void followDocumentManager(vn::appfw::DocumentManager& documents)
    {
        connections_.push_back(
            documents.current_changed.connect([this](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) { setDocument(owner.current()); }));
        setDocument(documents.current());
    }

    /**
     * @brief Shows one document.
     *
     * @param document Document to show; nullptr means "no current document" (empty state). A non-mesh document shows
     *                 its type and title and marks the counts as unavailable.
     */
    void setDocument(vn::appfw::Document* document)
    {
        model_connection_.disconnect();
        updateLabels(document);
        if (auto* mesh = dynamic_cast<MeshDocument*>(document)) {
            model_connection_ = mesh->changed.connect([this](vn::appfw::ContentDocument& changed) { updateLabels(static_cast<MeshDocument*>(&changed)); });
        }
    }

    /// Returns to the "no current document" state.
    void clear()
    {
        type_label_->setText(noneText());
        title_label_->setText(noneText());
        vertices_label_->setText(noneText());
        triangles_label_->setText(noneText());
        meshes_label_->setText(noneText());
    }

  public:
    /// @return The current text of the type row (for tests).
    QString typeText() const
    {
        return type_label_->text();
    }

    /// @return The current text of the title row.
    QString titleText() const
    {
        return title_label_->text();
    }

    /// @return The current text of the vertex row.
    QString verticesText() const
    {
        return vertices_label_->text();
    }

    /// @return The current text of the triangle row.
    QString trianglesText() const
    {
        return triangles_label_->text();
    }

    /// @return The current text of the mesh-count row.
    QString meshesText() const
    {
        return meshes_label_->text();
    }

  private:
    /**
     * @brief Writes a document's type, title and counts into the five labels.
     *
     * @param document Document to show; nullptr means no current document.
     */
    void updateLabels(const vn::appfw::Document* document)
    {
        if (document == nullptr) {
            clear();
            return;
        }

        const auto* mesh = dynamic_cast<const MeshDocument*>(document);
        type_label_->setText(textOf(document->typeId()));
        title_label_->setText(textOf(document->title()));
        vertices_label_->setText(mesh != nullptr ? QString::number(static_cast<qulonglong>(mesh->vertexCount())) : notAMeshText());
        triangles_label_->setText(mesh != nullptr ? QString::number(static_cast<qulonglong>(mesh->triangleCount())) : notAMeshText());
        meshes_label_->setText(mesh != nullptr ? QString::number(static_cast<qulonglong>(mesh->meshCount())) : notAMeshText());
    }

    /**
     * @brief Adds one "name + value" row.
     *
     * @param root    Parent widget for the new label.
     * @param layout  Grid layout to add the row to.
     * @param row     Row number; advanced after the call.
     * @param name    Caption text.
     * @param value   Value label.
     */
    static void addRow(QWidget* root, QGridLayout* layout, int& row, const vn::String& name, QLabel* value)
    {
        auto* caption = new QLabel(textOf(name), root);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(caption, row, 0, Qt::AlignRight | Qt::AlignVCenter);
        layout->addWidget(value, row, 1);
        ++row;
    }

    /**
     * @brief Converts a Vine UTF-8 string to QString.
     *
     * @param text UTF-8 text.
     * @return The same text as QString.
     */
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

  private:
    QLabel*                     type_label_      = nullptr;
    QLabel*                     title_label_     = nullptr;
    QLabel*                     vertices_label_  = nullptr;
    QLabel*                     triangles_label_ = nullptr;
    QLabel*                     meshes_label_    = nullptr;
    std::vector<vn::Connection> connections_;
    /// Content-change subscription for the current document; rebound when the document changes.
    vn::Connection model_connection_;
};

} // namespace meshstudio

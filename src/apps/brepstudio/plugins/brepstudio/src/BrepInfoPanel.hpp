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

#include "BrepDocument.hpp"

namespace brepstudio
{

/**
 * @brief Information panel: current `brep` document type, title and product/geometry counts.
 *
 * @details
 * - The panel owns no state and follows the document manager's current document itself. A content change re-reads
 *   the counts from the document.
 */
class BrepInfoPanel : public vn::appfw::gui::Control {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Parent widget; the dock re-parents it after takeover.
     */
    explicit BrepInfoPanel(QWidget* parent = nullptr)
      : Control(new QWidget(parent))
    {
        auto* root   = impl<QWidget>();
        auto* layout = new QGridLayout(root);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setHorizontalSpacing(12);
        layout->setVerticalSpacing(6);

        type_label_      = new QLabel(root);
        title_label_     = new QLabel(root);
        parts_label_     = new QLabel(root);
        bodies_label_    = new QLabel(root);
        faces_label_     = new QLabel(root);
        edges_label_     = new QLabel(root);
        triangles_label_ = new QLabel(root);

        int row = 0;
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Type"), type_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Title"), title_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Parts"), parts_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Bodies"), bodies_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Faces"), faces_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Edges"), edges_label_);
        addRow(root, layout, row, vn::appfw::translate("brepstudio", "Triangles"), triangles_label_);
        layout->setRowStretch(row, 1);

        clear();
    }

  public:
    /**
     * @brief Makes the panel follow a document manager's current document.
     *
     * @param documents Document manager to follow; borrowed and must outlive the panel.
     */
    void followDocumentManager(vn::appfw::DocumentManager& documents)
    {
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
        document_connection_.disconnect();
        updateLabels(document);
        if (auto* brep = dynamic_cast<BrepDocument*>(document)) {
            document_connection_ = brep->changed.connect([this](vn::appfw::ContentDocument& changed) {
                updateLabels(static_cast<BrepDocument*>(&changed));
            });
        }
    }

    /// @return Type label text.
    QString typeText() const
    {
        return type_label_->text();
    }

    /// @return Title label text.
    QString titleText() const
    {
        return title_label_->text();
    }

    /// @return Parts label text.
    QString partsText() const
    {
        return parts_label_->text();
    }

    /// @return Bodies label text.
    QString bodiesText() const
    {
        return bodies_label_->text();
    }

    /// @return Faces label text.
    QString facesText() const
    {
        return faces_label_->text();
    }

    /// @return Edges label text.
    QString edgesText() const
    {
        return edges_label_->text();
    }

    /// @return Triangles label text.
    QString trianglesText() const
    {
        return triangles_label_->text();
    }

  private:
    void updateLabels(const vn::appfw::Document* document)
    {
        if (document == nullptr) {
            clear();
            return;
        }
        const auto* brep = document->typeId() == vn::String(BrepDocument::kTypeId)
                             ? dynamic_cast<const BrepDocument*>(document)
                             : nullptr;
        type_label_->setText(textOf(document->typeId()));
        title_label_->setText(textOf(document->title()));
        const QString none = brep == nullptr ? notADocumentText() : QString();
        parts_label_->setText(brep != nullptr ? QString::number(static_cast<qulonglong>(brep->partCount()))
                                              : none);
        bodies_label_->setText(brep != nullptr ? QString::number(static_cast<qulonglong>(brep->bodyCount()))
                                               : none);
        faces_label_->setText(brep != nullptr ? QString::number(static_cast<qulonglong>(brep->faceCount()))
                                              : none);
        edges_label_->setText(brep != nullptr ? QString::number(static_cast<qulonglong>(brep->edgeCount()))
                                              : none);
        triangles_label_->setText(brep != nullptr ? QString::number(static_cast<qulonglong>(brep->triangleCount()))
                                                  : none);
    }

    void clear()
    {
        const QString none = noneText();
        type_label_->setText(none);
        title_label_->setText(none);
        parts_label_->setText(none);
        bodies_label_->setText(none);
        faces_label_->setText(none);
        edges_label_->setText(none);
        triangles_label_->setText(none);
    }

    static void addRow(QWidget* root, QGridLayout* layout, int& row, const vn::String& name, QLabel* value)
    {
        auto* caption = new QLabel(textOf(name), root);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(caption, row, 0, Qt::AlignRight | Qt::AlignVCenter);
        layout->addWidget(value, row, 1);
        ++row;
    }

    static QString textOf(const vn::String& text)
    {
        return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
    }

    static QString noneText()
    {
        return QCoreApplication::translate("brepstudio", "— (no current document)");
    }

    static QString notADocumentText()
    {
        return QCoreApplication::translate("brepstudio", "— (not a B-rep document)");
    }

  private:
    QLabel*                     type_label_ = nullptr;
    QLabel*                     title_label_ = nullptr;
    QLabel*                     parts_label_ = nullptr;
    QLabel*                     bodies_label_ = nullptr;
    QLabel*                     faces_label_ = nullptr;
    QLabel*                     edges_label_ = nullptr;
    QLabel*                     triangles_label_ = nullptr;
    vn::appfw::Document*        document_ = nullptr;
    std::vector<vn::Connection> connections_;
    vn::Connection              document_connection_;
};

} // namespace brepstudio

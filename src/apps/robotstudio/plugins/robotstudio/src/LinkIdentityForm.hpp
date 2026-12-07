#pragma once

#include <functional>

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QString>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

/**
 * @brief The two facts that name a link: its own name, and the link it hangs from.
 *
 * @details
 * - THE IDENTITY STRIP OF THE LINK INFORMATION PANEL: a name and a parent are what the rest of the builder (the list,
 *   the picture, every command that names a link) address, so they stay visible above the pages instead of being one
 *   more section of a page (`G3`, `G12`).
 * - THE FORM HOLDS NO MODEL: it fills itself from a link and its carrier joint and answers the values its fields carry.
 *   The panel turns those values into `rename_link` / `set_link_parent`; the command edits the definition (`C8`, `G1`).
 * - A CHANGE IS COMMITTED BY A BUTTON, NOT PER KEYSTROKE: one edit is one definition install and one content change
 *   (`C9`), and the form compares its fields with the values it was filled from, so pressing a button with nothing
 *   changed performs no edit at all.
 * - A DRAFT SURVIVES A CONTENT CHANGE: `rebase()` follows the definition in every field the user did not touch, so
 *   another surface's edit does not throw away half-typed text (`2.31`).
 */
class LinkIdentityForm final : public QWidget {
  public:
    /**
     * @brief Builds the two rows; nothing is shown until `setLink()`.
     *
     * @param parent Passed to the widget; a dock re-parents it when it takes the panel over.
     */
    explicit LinkIdentityForm(QWidget* parent = nullptr)
      : QWidget(parent)
    {
        auto* grid = new QGridLayout(this);
        grid->setContentsMargins(8, 6, 8, 2);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);

        name_edit_ = new QLineEdit(this);
        rename_    = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Rename")), this);
        auto* name_row = new QHBoxLayout();
        name_row->addWidget(name_edit_, 1);
        name_row->addWidget(rename_);
        addRow(*grid, 0, vn::appfw::translate(u8"robotstudio", u8"Name"), name_row);

        parent_choice_ = new QComboBox(this);
        apply_parent_  = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Apply parent")), this);
        parent_choice_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        auto* parent_row = new QHBoxLayout();
        parent_row->addWidget(parent_choice_, 1);
        parent_row->addWidget(apply_parent_);
        addRow(*grid, 1, vn::appfw::translate(u8"robotstudio", u8"Parent link"), parent_row);

        QObject::connect(rename_, &QPushButton::clicked, this, [this]() {
            if (on_rename) {
                on_rename();
            }
        });
        QObject::connect(apply_parent_, &QPushButton::clicked, this, [this]() {
            if (on_apply_parent) {
                on_apply_parent();
            }
        });
        // Enter in the name field is the Rename button.
        QObject::connect(name_edit_, &QLineEdit::returnPressed, this, [this]() {
            if (on_rename) {
                on_rename();
            }
        });

        clear();
    }

  public:
    /// Fired when the user commits the name field.
    std::function<void()> on_rename;
    /// Fired when the user commits the parent field.
    std::function<void()> on_apply_parent;

    /**
     * @brief Fills the form from one link and the joint that carries it, dropping whatever the fields held.
     *
     * @param link     The link the builder surfaces name.
     * @param joint    The joint that carries it; null for the base link.
     * @param editable Whether this document IS the definition (a scene's device is shown, never edited).
     * @param device   The device the link belongs to: its links are the parent combo's choices.
     */
    void setLink(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint, bool editable,
                 const vn::robotics::workcell::Device& device)
    {
        applyBaseline(link, joint, editable, device, false);
    }

    /**
     * @brief Brings the form to a new baseline without discarding what the user typed.
     *
     * @param link     The link the builder surfaces name.
     * @param joint    The joint that carries it; null for the base link.
     * @param editable Whether this document IS the definition.
     * @param device   The device the link belongs to.
     */
    void rebase(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint, bool editable,
                const vn::robotics::workcell::Device& device)
    {
        applyBaseline(link, joint, editable, device, true);
    }

    /// Disables and clears the form: there is no link to show.
    void clear()
    {
        initial_name_.clear();
        initial_parent_.clear();
        parent_editable_ = false;
        {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->clear();
        }
        {
            const QSignalBlocker blocker(parent_choice_);
            parent_choice_->clear();
        }
        name_edit_->setEnabled(false);
        rename_->setEnabled(false);
        parent_choice_->setEnabled(false);
        apply_parent_->setEnabled(false);
        setEnabled(false);
    }

    /// The name field's text, without surrounding whitespace.
    [[nodiscard]] QString nameText() const
    {
        return name_edit_->text().trimmed();
    }

    /// Whether the name field differs from the name the form was filled with.
    [[nodiscard]] bool nameChanged() const
    {
        return nameText() != initial_name_;
    }

    /// Puts one name into the field without committing it (a case drives the same path the button does).
    ///
    /// @param text The name to show.
    void setNameText(const QString& text)
    {
        const QSignalBlocker blocker(name_edit_);
        name_edit_->setText(text);
    }

    /// The parent combo's current text.
    [[nodiscard]] QString parentChoice() const
    {
        return parent_choice_->currentText();
    }

    /// Puts one name into the parent combo without committing it.
    ///
    /// @param name The name to select.
    void setParentChoice(const QString& name)
    {
        parent_choice_->setCurrentIndex(parent_choice_->findText(name));
    }

    /// Whether the parent combo differs from the parent the form was filled with.
    [[nodiscard]] bool parentChanged() const
    {
        return parent_editable_ && parentChoice() != initial_parent_;
    }

    /// Whether the shown link has a parent to change (the base link does not).
    [[nodiscard]] bool parentEditable() const
    {
        return parent_editable_;
    }

  private:
    /**
     * @brief Adds one caption and one field row.
     *
     * @param grid    The form's grid.
     * @param row     The grid row to fill.
     * @param caption The translated caption.
     * @param fields  The row's fields.
     */
    static void addRow(QGridLayout& grid, int row, const vn::String& caption, QLayout* fields)
    {
        auto* label = new QLabel(productText(caption), grid.parentWidget());
        grid.addWidget(label, row, 0, Qt::AlignRight | Qt::AlignVCenter);
        grid.addLayout(fields, row, 1);
    }

    /**
     * @brief Fills the form from one link and the joint that carries it.
     *
     * @details
     * - `keep_edits` is the difference between "show another link" and "the definition changed under this form": only
     *   the second keeps what the user typed (`rebase()`).
     * - The combo lists every link and lets the kit refuse the impossible ones (this link, a descendant): a second
     *   "what may be a parent" rule in the panel would be the answer the kit already owns (`G1`).
     *
     * @param link       The link the builder surfaces name.
     * @param joint      The joint that carries it; null for the base link.
     * @param editable   Whether this document IS the definition.
     * @param device     The device whose links are the parent choices.
     * @param keep_edits true to leave a field the user changed alone.
     */
    void applyBaseline(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint,
                       bool editable, const vn::robotics::workcell::Device& device, bool keep_edits)
    {
        const bool keep_name = keep_edits && name_edit_->text().trimmed() != initial_name_;
        const bool keep_parent = keep_edits && parent_editable_ && parent_choice_->currentText() != initial_parent_;

        initial_name_ = productText(link.name());
        if (!keep_name) {
            const QSignalBlocker blocker(name_edit_);
            name_edit_->setText(initial_name_);
        }

        const QString chosen_parent = keep_parent ? parent_choice_->currentText() : QString();
        initial_parent_ =
          productText(joint != nullptr && joint->parentLink() != nullptr ? joint->parentLink()->name() : vn::String());
        parent_editable_ = editable && joint != nullptr;
        {
            const QSignalBlocker blocker(parent_choice_);
            parent_choice_->clear();
            for (const vn::raw_ptr<vn::robotics::workcell::Link> candidate : device.links()) {
                if (candidate != nullptr) {
                    parent_choice_->addItem(productText(candidate->name()));
                }
            }
            parent_choice_->setCurrentIndex(
              parent_choice_->findText(keep_parent && !chosen_parent.isEmpty() ? chosen_parent : initial_parent_));
        }
        parent_choice_->setEnabled(parent_editable_);
        apply_parent_->setEnabled(parent_editable_);
        name_edit_->setEnabled(editable);
        rename_->setEnabled(editable);
        setEnabled(true);
    }

  private:
    QLineEdit*   name_edit_{ nullptr };
    QPushButton* rename_{ nullptr };
    QComboBox*   parent_choice_{ nullptr };
    QPushButton* apply_parent_{ nullptr };

    QString initial_name_;
    QString initial_parent_;
    bool    parent_editable_{ false };
};

} // namespace robotstudio

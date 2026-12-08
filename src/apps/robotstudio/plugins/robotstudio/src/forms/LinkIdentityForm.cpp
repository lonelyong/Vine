#include "LinkIdentityForm.hpp"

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

LinkIdentityForm::LinkIdentityForm(QWidget* parent)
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

void LinkIdentityForm::setLink(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint,
                               bool editable, const vn::robotics::workcell::Device& device)
{
    applyBaseline(link, joint, editable, device, false);
}

void LinkIdentityForm::rebase(const vn::robotics::workcell::Link& link, const vn::robotics::workcell::Joint* joint,
                              bool editable, const vn::robotics::workcell::Device& device)
{
    applyBaseline(link, joint, editable, device, true);
}

void LinkIdentityForm::clear()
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

void LinkIdentityForm::addRow(QGridLayout& grid, int row, const vn::String& caption, QLayout* fields)
{
    auto* label = new QLabel(productText(caption), grid.parentWidget());
    grid.addWidget(label, row, 0, Qt::AlignRight | Qt::AlignVCenter);
    grid.addLayout(fields, row, 1);
}

void LinkIdentityForm::applyBaseline(const vn::robotics::workcell::Link& link,
                                     const vn::robotics::workcell::Joint* joint, bool editable,
                                     const vn::robotics::workcell::Device& device, bool keep_edits)
{
    const bool keep_name   = keep_edits && name_edit_->text().trimmed() != initial_name_;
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

} // namespace robotstudio

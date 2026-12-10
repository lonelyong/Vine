#include "DeviceMetadataPanel.hpp"

#include <cstddef>
#include <utility>

#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QString>
#include <QTimer>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/KinematicsBase.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/**
 * @brief The solver words the metadata page offers, in offer order.
 *
 * @return The kinds; `None` first, because it is the stored "no preference" answer.
 */
constexpr vn::robotics::kinematics::IKSolverType kIkSolvers[] = {
    vn::robotics::kinematics::IKSolverType::None,
    vn::robotics::kinematics::IKSolverType::Pieper,
    vn::robotics::kinematics::IKSolverType::Iterative,
};

} // namespace

DeviceMetadataPanel::DeviceMetadataPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());
    root->setContentsMargins(0, 0, 0, 0);

    tabs_ = new QTabWidget(impl<QWidget>());
    tabs_->setDocumentMode(true);
    root->addWidget(tabs_, 1);

    // The metadata page: the fixed identity/product/version fields, then the solver preference.
    auto* metadata_page = new QWidget(tabs_);
    auto* form          = new QFormLayout(metadata_page);
    form->setContentsMargins(8, 8, 8, 8);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(6);

    kind_ = new QLabel(metadata_page);
    form->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Device type")), kind_);

    for (std::size_t index = 0; index < fields_.size(); ++index) {
        auto* edit   = new QLineEdit(metadata_page);
        fields_[index] = edit;
        form->addRow(productText(captionOf(static_cast<Field>(index))), edit);
        // A commit, not a keystroke: one finished field is one definition install, and only the fields a user changed
        // are written because the page composes the whole value from the document's own metadata.
        QObject::connect(edit, &QLineEdit::editingFinished, edit, [this]() { commitMetadata(); });
    }

    ik_caption_ = new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"IK type")), metadata_page);
    ik_         = new QComboBox(metadata_page);
    for (const vn::robotics::kinematics::IKSolverType solver : kIkSolvers) {
        ik_->addItem(ikSolverText(solver), static_cast<int>(solver));
    }
    form->addRow(ik_caption_, ik_);
    QObject::connect(ik_, &QComboBox::activated, ik_, [this](int) { commitMetadata(); });

    joint_count_ = new QLabel(metadata_page);
    form->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Joints")), joint_count_);

    created_ = new QLabel(metadata_page);
    form->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Created")), created_);
    modified_ = new QLabel(metadata_page);
    form->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Modified")), modified_);

    tabs_->addTab(metadata_page, productText(vn::appfw::translate(u8"robotstudio", u8"Metadata")));

    // The parameters page: the package's free key/value map, one row per entry.
    parameters_page_ = new QWidget(tabs_);
    auto* page_layout = new QVBoxLayout(parameters_page_);
    page_layout->setContentsMargins(8, 8, 8, 8);

    parameters_ = new QTreeWidget(parameters_page_);
    parameters_->setColumnCount(2);
    parameters_->setHeaderLabels({ productText(vn::appfw::translate(u8"robotstudio", u8"Key")),
                                   productText(vn::appfw::translate(u8"robotstudio", u8"Value")) });
    parameters_->setRootIsDecorated(false);
    parameters_->setUniformRowHeights(true);
    parameters_->setSelectionMode(QAbstractItemView::SingleSelection);
    parameters_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    parameters_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    page_layout->addWidget(parameters_, 1);

    auto* buttons      = new QHBoxLayout();
    add_parameter_    = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Add")), parameters_page_);
    remove_parameter_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Remove")), parameters_page_);
    buttons->addWidget(add_parameter_);
    buttons->addWidget(remove_parameter_);
    buttons->addStretch(1);
    page_layout->addLayout(buttons);

    tabs_->addTab(parameters_page_, productText(vn::appfw::translate(u8"robotstudio", u8"Parameters")));

    // A CELL COMMIT IS DEFERRED OUT OF `itemChanged`: the commit installs a definition, whose `changed` signal
    // rebuilds this table, and clearing the items from inside their own signal is the one Qt trap to keep out.
    QObject::connect(parameters_, &QTreeWidget::itemChanged, parameters_, [this](QTreeWidgetItem*, int) {
        if (!updating_) {
            QTimer::singleShot(0, parameters_, [this]() { commitParameters(); });
        }
    });
    QObject::connect(parameters_, &QTreeWidget::currentItemChanged, parameters_,
                     [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
                         if (!updating_) {
                             selected_key_ = current != nullptr ? current->text(0) : QString();
                         }
                     });
    QObject::connect(add_parameter_, &QPushButton::clicked, add_parameter_, [this]() { addParameterRow(); });
    QObject::connect(remove_parameter_, &QPushButton::clicked, remove_parameter_, [this]() {
        const int row = parameters_->currentItem() != nullptr ? parameters_->indexOfTopLevelItem(parameters_->currentItem())
                                                              : -1;
        removeParameterRow(row);
    });

    rebuild();
}

bool DeviceMetadataPanel::editable() const
{
    return document() != nullptr && document()->definitionDevice() != nullptr;
}

QString DeviceMetadataPanel::fieldText(const char* caption) const
{
    const QLineEdit* const field = fieldWidget(caption);
    return field != nullptr ? field->text() : QString();
}

void DeviceMetadataPanel::putFieldText(const char* caption, const QString& text)
{
    QLineEdit* const field = fieldWidget(caption);
    if (field != nullptr) {
        field->setText(text);
    }
}

void DeviceMetadataPanel::commitFields()
{
    commitMetadata();
}

bool DeviceMetadataPanel::ikFieldVisible() const
{
    return ik_ != nullptr && !ik_->isHidden();
}

int DeviceMetadataPanel::ikTypeIndex() const
{
    return ik_ != nullptr ? ik_->currentIndex() : -1;
}

void DeviceMetadataPanel::selectIkType(int index)
{
    if (ik_ == nullptr || index < 0 || index >= ik_->count()) {
        return;
    }
    ik_->setCurrentIndex(index);
    commitMetadata();
}

int DeviceMetadataPanel::parameterCount() const
{
    return parameters_ != nullptr ? parameters_->topLevelItemCount() : 0;
}

QString DeviceMetadataPanel::parameterCell(int row, int column) const
{
    const QTreeWidgetItem* const item = parameters_ != nullptr ? parameters_->topLevelItem(row) : nullptr;
    return item != nullptr ? item->text(column) : QString();
}

void DeviceMetadataPanel::setParameterCell(int row, int column, const QString& text)
{
    QTreeWidgetItem* const item = parameters_ != nullptr ? parameters_->topLevelItem(row) : nullptr;
    if (item == nullptr) {
        return;
    }
    updating_ = true;
    item->setText(column, text);
    updating_ = false;
    commitParameters();
}

void DeviceMetadataPanel::addParameterRow()
{
    if (!editable()) {
        return;
    }
    updating_ = true;
    auto* item = new QTreeWidgetItem(parameters_);
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    parameters_->setCurrentItem(item);
    updating_ = false;
    selected_key_.clear();
    parameters_->editItem(item, 0);
}

void DeviceMetadataPanel::removeParameterRow(int row)
{
    if (!editable() || row < 0 || row >= parameterCount()) {
        return;
    }
    updating_ = true;
    delete parameters_->takeTopLevelItem(row);
    updating_ = false;
    selected_key_.clear();
    commitParameters();
}

void DeviceMetadataPanel::rebuild()
{
    const vn::robotics::workcell::Device* const device    = builderDevice();
    const bool                                  can_write = editable();
    shown_device_                                         = device;

    tabs_->setEnabled(device != nullptr);
    stateFields(device, can_write);
    stateParameters(device, can_write);
}

void DeviceMetadataPanel::onViewStateChanged()
{
    // The page follows the SELECTED device: a pick that names another one rebuilds it, while a pose names the same
    // device and changes no field. No row here feeds the view, so this rebuild never runs inside this panel's signal.
    if (builderDevice() != shown_device_) {
        rebuild();
    }
}

vn::String DeviceMetadataPanel::captionOf(Field field)
{
    switch (field) {
        case Field::Id:
            return vn::appfw::translate(u8"robotstudio", u8"ID");
        case Field::Name:
            return vn::appfw::translate(u8"robotstudio", u8"Name");
        case Field::Description:
            return vn::appfw::translate(u8"robotstudio", u8"Description");
        case Field::Serial:
            return vn::appfw::translate(u8"robotstudio", u8"Serial number");
        case Field::Manufacturer:
            return vn::appfw::translate(u8"robotstudio", u8"Manufacturer");
        case Field::Author:
            return vn::appfw::translate(u8"robotstudio", u8"Author");
        case Field::Model:
            return vn::appfw::translate(u8"robotstudio", u8"Model");
        case Field::Version:
            return vn::appfw::translate(u8"robotstudio", u8"Version");
        case Field::Count:
        default:
            return {};
    }
}

vn::String& DeviceMetadataPanel::metadataField(vn::robotics::workcell::DeviceMetadata& metadata, Field field)
{
    switch (field) {
        case Field::Id:
            return metadata.id;
        case Field::Description:
            return metadata.description;
        case Field::Serial:
            return metadata.sn;
        case Field::Manufacturer:
            return metadata.manufacturer;
        case Field::Author:
            return metadata.author;
        case Field::Model:
            return metadata.model;
        case Field::Version:
            return metadata.version;
        case Field::Name:
        default:
            return metadata.name;
    }
}

QLineEdit* DeviceMetadataPanel::fieldWidget(const char* caption) const
{
    const QString wanted = productText(vn::appfw::translate("robotstudio", caption));
    for (std::size_t index = 0; index < fields_.size(); ++index) {
        if (fields_[index] != nullptr && productText(captionOf(static_cast<Field>(index))) == wanted) {
            return fields_[index];
        }
    }
    return nullptr;
}

void DeviceMetadataPanel::commitMetadata()
{
    if (updating_) {
        return;
    }
    RoboticsDocument* const document = this->document();
    const vn::robotics::workcell::Device* const device = document != nullptr ? document->definitionDevice() : nullptr;
    if (device == nullptr) {
        return;
    }

    // The page states the WHOLE metadata, starting from the definition's own value: a timestamp or a normalized unit
    // the page does not show survives, because the edit never composes a metadata from empty fields (`G1`).
    vn::robotics::workcell::DeviceMetadata metadata = device->metadata();
    for (std::size_t index = 0; index < fields_.size(); ++index) {
        if (fields_[index] != nullptr) {
            metadataField(metadata, static_cast<Field>(index)) = commandText(fields_[index]->text().trimmed());
        }
    }
    if (dynamic_cast<const vn::robotics::workcell::MotionDevice*>(device) != nullptr && ik_ != nullptr) {
        metadata.ik_solver_type = static_cast<vn::robotics::kinematics::IKSolverType>(ik_->currentData().toInt());
    }

    const kit::EditResult result = document->setMetadata(metadata);
    if (!result.ok) {
        report(result.reason);
    }
    // The install announces `changed`, so the page is restated either way; a refusal keeps the definition's values.
    rebuild();
}

vn::robotics::workcell::DeviceData::AdditionalParameters DeviceMetadataPanel::parameterMap(bool& valid) const
{
    vn::robotics::workcell::DeviceData::AdditionalParameters parameters;
    valid = true;
    for (int row = 0; row < parameterCount(); ++row) {
        const QTreeWidgetItem* const item = parameters_->topLevelItem(row);
        const QString                key  = item->text(0).trimmed();
        if (key.isEmpty()) {
            // A row whose key is still being typed states no parameter: the file writes `<string name="..."/>`, so
            // there is nothing to store yet.
            continue;
        }
        if (!parameters.emplace(commandText(key), commandText(item->text(1))).second) {
            valid = false;
        }
    }
    return parameters;
}

void DeviceMetadataPanel::commitParameters()
{
    if (updating_) {
        return;
    }
    RoboticsDocument* const                     document = this->document();
    const vn::robotics::workcell::Device* const device   = document != nullptr ? document->definitionDevice() : nullptr;
    if (device == nullptr) {
        return;
    }

    bool valid = true;
    const vn::robotics::workcell::DeviceData::AdditionalParameters parameters = parameterMap(valid);
    if (!valid) {
        report(vn::appfw::translate(u8"robotstudio", u8"Duplicate parameter keys are not allowed."));
        rebuild();
        return;
    }

    const kit::EditResult result = document->setAdditionalParameters(parameters);
    if (!result.ok) {
        report(result.reason);
    }
    rebuild();
}

void DeviceMetadataPanel::stateFields(const vn::robotics::workcell::Device* device, bool editable)
{
    updating_ = true;

    vn::robotics::workcell::DeviceMetadata metadata = device != nullptr ? device->metadata()
                                                                       : vn::robotics::workcell::DeviceMetadata{};
    for (std::size_t index = 0; index < fields_.size(); ++index) {
        if (fields_[index] == nullptr) {
            continue;
        }
        fields_[index]->setText(productText(metadataField(metadata, static_cast<Field>(index))));
        fields_[index]->setEnabled(editable);
    }

    kind_->setText(device != nullptr ? deviceKindText(device->deviceKind()) : QString());
    joint_count_->setText(device != nullptr ? QString::number(static_cast<qulonglong>(device->joints().size()))
                                            : QString());
    created_->setText(productText(metadata.create_time));
    modified_->setText(productText(metadata.modified_time));

    // Only a motion device records a solver preference: a fixed definition, a rigid object or nothing shows no row.
    const bool is_motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(device) != nullptr;
    ik_caption_->setVisible(is_motion);
    ik_->setVisible(is_motion);
    if (is_motion) {
        const int index = ik_->findData(static_cast<int>(metadata.ik_solver_type));
        ik_->setCurrentIndex(index >= 0 ? index : 0);
        ik_->setEnabled(editable);
    }

    updating_ = false;
}

void DeviceMetadataPanel::stateParameters(const vn::robotics::workcell::Device* device, bool editable)
{
    updating_ = true;

    const QString keep = !selected_key_.isEmpty()
                           ? selected_key_
                           : (parameters_->currentItem() != nullptr ? parameters_->currentItem()->text(0) : QString());
    parameters_->clear();
    if (device != nullptr) {
        for (const auto& entry : device->additionalParameters()) {
            auto* item = new QTreeWidgetItem(parameters_);
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            item->setText(0, productText(entry.first));
            item->setText(1, productText(entry.second));
            if (!keep.isEmpty() && item->text(0) == keep) {
                parameters_->setCurrentItem(item);
            }
        }
    }

    parameters_->setEnabled(editable);
    add_parameter_->setEnabled(editable);
    remove_parameter_->setEnabled(editable);
    updating_ = false;
}

} // namespace robotstudio

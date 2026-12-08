#include "TeachingPanel.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QLayoutItem>
#include <QScrollArea>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include "JointSlider.hpp"
#include "JointUnits.hpp"
#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

TeachingPanel::TeachingPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    message_ = new QLabel(impl<QWidget>());
    message_->setWordWrap(true);
    root->addWidget(message_);

    // A workcell may hold a fixture, a robot and a positioner; their rows scroll rather than clip the dock.
    auto* scroll = new QScrollArea(impl<QWidget>());
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* host = new QWidget(scroll);
    rows_      = new QVBoxLayout(host);
    rows_->setContentsMargins(0, 0, 0, 0);
    rows_->setSpacing(4);
    scroll->setWidget(host);
    root->addWidget(scroll, 1);

    rebuild();
}

void TeachingPanel::setJointValue(int slider, double value)
{
    SliderInfo* info = sliderInfoMutable(slider);
    if (info == nullptr) {
        return;
    }
    info->row->setValue(value);
    info->row->commit();
}

void TeachingPanel::onViewStateChanged()
{
    // A pose another surface wrote (a command, a home move, an IK solve) must move the rows too. A move stops a
    // pending write and never commits, so this is safe from inside a row's own signal.
    RoboticsDocument* document = this->document();
    if (document == nullptr || rows_shown_.empty()) {
        return;
    }
    const SceneSource source = document->sceneSource();
    if (source.state != nullptr) {
        syncValues(*source.state);
    }
}

std::vector<const vn::robotics::workcell::MotionDevice*> TeachingPanel::motionDevicesOf(const SceneSource& source)
{
    std::vector<const vn::robotics::workcell::MotionDevice*> devices;
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(object);
        if (motion != nullptr) {
            devices.push_back(motion);
        }
    }
    return devices;
}

std::vector<const vn::robotics::workcell::MotionDevice*>
TeachingPanel::movableDevicesOf(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices)
{
    std::vector<const vn::robotics::workcell::MotionDevice*> movable;
    for (const vn::robotics::workcell::MotionDevice* device : devices) {
        for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device->joints()) {
            if (joint != nullptr && !joint->dofInfos().empty()) {
                movable.push_back(device);
                break;
            }
        }
    }
    return movable;
}

TeachingPanel::Bounds TeachingPanel::teachingRange(const vn::robotics::kinematics::DofInfo& dof)
{
    if (dof.isBounded()) {
        return Bounds{ .lower = dof.lower, .upper = dof.upper };
    }
    if (dof.type == vn::robotics::kinematics::DofType::PrismaticJoint) {
        return Bounds{ .lower = -10000.0, .upper = 10000.0 };
    }
    return Bounds{ .lower = -2.0 * 3.14159265358979323846, .upper = 2.0 * 3.14159265358979323846 };
}

bool TeachingPanel::showsDevices(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices) const
{
    if (devices.size() != groups_.size()) {
        return false;
    }
    for (std::size_t index = 0; index < devices.size(); ++index) {
        if (groups_[index].device != devices[index]) {
            return false;
        }
    }
    return true;
}

void TeachingPanel::clearRows()
{
    rows_shown_.clear();
    groups_.clear();
    while (QLayoutItem* item = rows_->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

void TeachingPanel::buildRows(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices)
{
    for (const vn::robotics::workcell::MotionDevice* device : devices) {
        const int group_index = static_cast<int>(groups_.size());

        auto* label = new QLabel(productText(device->name()), impl<QWidget>());
        QFont font  = label->font();
        font.setBold(true);
        label->setFont(font);
        rows_->addWidget(label);
        groups_.push_back(Group{ .label = label, .device = device });

        // The Q offset is the flattened `Device::joints()` order `getQ` / `setQ` use: a fixed joint owns no slot, so
        // it does not advance the offset. The BOUNDS come from the joint being walked, never from a second list, so
        // a branched definition's flattened order and one chain's order cannot disagree about which range is which.
        std::size_t offset = 0;
        for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device->joints()) {
            if (joint == nullptr) {
                continue;
            }
            const std::vector<vn::robotics::kinematics::DofInfo>& dofs = joint->dofInfos();
            for (std::size_t dof = 0; dof < dofs.size(); ++dof, ++offset) {
                const QString caption = jointLabelText(*joint, dof, dofs.size());
                const Bounds  bounds  = teachingRange(dofs[dof]);

                auto* row = new JointSlider(impl<QWidget>());
                row->setJoint(caption, jointUnits(dofs[dof].type), bounds.lower, bounds.upper);
                row->on_commit = [this, group_index](double) { commitDevice(group_index); };
                rows_->addWidget(row);

                rows_shown_.push_back(SliderInfo{ .device = group_index, .offset = offset, .label = caption, .row = row });
            }
        }
    }
    rows_->addStretch(1);
}

void TeachingPanel::syncValues(const vn::robotics::kinematics::State& state)
{
    for (SliderInfo& info : rows_shown_) {
        const vn::robotics::workcell::MotionDevice* device = groupDevice(info.device);
        if (device == nullptr) {
            continue;
        }
        const vn::robotics::kinematics::Q current = device->getQ(state);
        if (info.offset < current.size()) {
            info.row->setValue(current[info.offset]);
        }
    }
}

QString TeachingPanel::jointLabelText(const vn::robotics::workcell::Joint& joint, std::size_t dof, std::size_t dof_count)
{
    QString name = productText(joint.name());
    if (name.isEmpty()) {
        name = productText(vn::appfw::translate(u8"robotstudio", u8"Joint"));
    }
    return dof_count > 1 ? QStringLiteral("%1 · %2").arg(name, QString::number(static_cast<qulonglong>(dof + 1))) : name;
}

void TeachingPanel::commitDevice(int device)
{
    RoboticsDocument*                           document = this->document();
    const vn::robotics::workcell::MotionDevice* target   = groupDevice(device);
    if (document == nullptr || target == nullptr) {
        return;
    }

    vn::robotics::kinematics::Q q;
    for (const SliderInfo& info : rows_shown_) {
        if (info.device == device) {
            q.push_back(info.row->value());
        }
    }

    const kit::EditResult result = document->applyJointValues(*target, q);
    if (result.ok) {
        return;
    }

    // Never silent (2.13), and never a row standing for a value the document does not hold.
    report(vn::appfw::translate(u8"robotstudio", u8"Posing the scene was refused: ") + result.reason);
    if (const SceneSource source = document->sceneSource(); source.state != nullptr) {
        syncValues(*source.state);
    }
}

void TeachingPanel::rebuild()
{
    RoboticsDocument* document = this->document();
    // Teaching poses a scene: its package stores the joint values a row writes, and a device definition stores none
    // (2.7). A device document states why it has no rows instead of offering rows whose values could not be saved.
    const bool is_scene = document != nullptr && document->workcell() != nullptr;

    SceneSource source;
    if (is_scene) {
        source = document->sceneSource();
    }
    const std::vector<const vn::robotics::workcell::MotionDevice*> devices = motionDevicesOf(source);
    const std::vector<const vn::robotics::workcell::MotionDevice*> movable = movableDevicesOf(devices);

    // The scene's own write announces `changed` from inside a row's commit; the same devices must not replace the row
    // that is emitting, so only a different device set rebuilds the rows (`C17`, `P8`).
    if (!showsDevices(movable)) {
        clearRows();
        buildRows(movable);
    }

    if (document == nullptr) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"— (no current document)")));
        message_->show();
        return;
    }
    if (!is_scene) {
        message_->setText(productText(vn::appfw::translate(
          u8"robotstudio", u8"Teaching poses a scene, and a device definition stores no joint values")));
        message_->show();
        return;
    }
    if (devices.empty()) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No motion device in this scene")));
        message_->show();
        return;
    }
    if (movable.empty()) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No movable joint in this scene")));
        message_->show();
        return;
    }
    message_->hide();

    if (source.state != nullptr) {
        syncValues(*source.state);
    }
}

} // namespace robotstudio

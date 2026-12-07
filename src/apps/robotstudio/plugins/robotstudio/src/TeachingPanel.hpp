#pragma once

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

/**
 * @brief `robotstudio.dock.teaching`: the scene's teaching surface, one row per degree of freedom and one write per
 * gesture (3.8).
 *
 * @details
 * - A SCENE IS THE ONLY DOCUMENT THIS PANEL TEACHES: a scene's package stores joint values (2.7), so a row writes
 *   content the document can save; a `.vdevpkg` stores a definition and no joint values, so building a device never
 *   jogs it. A device document states that reason instead of showing rows, because a dock the user opens always says
 *   what it is for (`G4`).
 * - THE PANEL WRITES THE STATE AND NOTHING ELSE: a row's commit calls `RoboticsDocument::applyJointValues`, which is
 *   where "the joint values a scene stores are its content" is decided (2.11). The panel never touches the document's
 *   flag, signal or save policy.
 * - ONE ROW PER DEGREE OF FREEDOM, BOUND BY THAT JOINT'S OWN FACTS: `buildRows()` reads `joint->dofInfos()` - the joint
 *   it is already walking - so a row's range is the one the definition states and `isBounded()` is the one rule for the
 *   model's "(0, 0) means unbounded". Nothing maps this panel's Q order onto a second list of bounds (`2.28`, `2.31`).
 * - A GESTURE IS THE ROW'S (`JointSlider`): a drag writes on release, an entry when its field is finished, a step
 *   button once per click, and a keyboard burst once per burst. This panel only says which device a row belongs to and
 *   what a write means.
 * - RE-SYNCING IS NOT A REBUILD: the scene's own write announces `changed` from inside a row's commit, so a refresh
 *   that finds the same device set only moves the rows to the state's values. Replacing the emitting widget there is
 *   the trap this rule keeps out (`C17`, `P8`).
 * - NO MOTION DEVICE AND NO MOVABLE JOINT ARE TWO SENTENCES: a scene without a device and a scene whose devices state
 *   only fixed joints are different facts, and a user looking at a robot that will not move needs the second one
 *   (`G4`).
 */
class TeachingPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit TeachingPanel(QWidget* parent = nullptr)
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

  public:
    /// Motion devices this panel shows rows for (a device whose joints are all fixed has none).
    int deviceCount() const
    {
        return static_cast<int>(groups_.size());
    }

    /// Rows (= degrees of freedom) across all devices.
    int sliderCount() const
    {
        return static_cast<int>(rows_shown_.size());
    }

    /// The sentence shown instead of the rows; empty while the panel shows rows.
    QString messageText() const
    {
        return message_->isHidden() ? QString() : message_->text();
    }

    /// The name of one device's group label.
    QString deviceLabel(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].label->text()
                                                                       : QString();
    }

    /// The caption of one row's joint.
    QString jointLabel(int slider) const
    {
        const SliderInfo* info = sliderInfo(slider);
        return info != nullptr ? info->label : QString();
    }

    /// The joint value a row currently stands for, in the model's unit.
    double sliderValue(int slider) const
    {
        const SliderInfo* info = sliderInfo(slider);
        return info != nullptr ? info->row->value() : 0.0;
    }

    /// What a row's number field reads, unit included (`"45.000 °"`).
    QString sliderText(int slider) const
    {
        const SliderInfo* info = sliderInfo(slider);
        return info != nullptr ? info->row->valueText() : QString();
    }

    /**
     * @brief One row's slider handle: what a case sends the events a hand and a wheel would.
     *
     * @param slider The row index.
     * @return The slider, or null for an index a rebuild has already dropped; borrowed.
     */
    QSlider* sliderWidget(int slider) const
    {
        const SliderInfo* info = sliderInfo(slider);
        return info != nullptr ? info->row->sliderHandle() : nullptr;
    }

    /**
     * @brief Moves a row the way a user would, and applies it.
     *
     * @param slider The row index.
     * @param value  The joint value to stand for, in the model's unit; clamped to the joint's range.
     */
    void setJointValue(int slider, double value)
    {
        SliderInfo* info = sliderInfoMutable(slider);
        if (info == nullptr) {
            return;
        }
        info->row->setValue(value);
        info->row->commit();
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override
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

  private:
    /// One device's caption and the device its rows were built for.
    struct Group {
        QLabel*                                     label{ nullptr };
        const vn::robotics::workcell::MotionDevice* device{ nullptr };
    };

    /// One degree of freedom's row.
    struct SliderInfo {
        /// Index into `groups_`.
        int device{ 0 };
        /// Index into the device's `getQ(state)` vector.
        std::size_t offset{ 0 };
        /// The joint's caption, mirrored so a seam can name a row after its widget is gone.
        QString label;
        /// The row widget.
        JointSlider* row{ nullptr };
    };

    /// The range a row accepts, in the model's unit.
    struct Bounds {
        double lower{ 0.0 };
        double upper{ 1.0 };
    };

    /**
     * @brief The motion devices of one scene, in the order the document lists them.
     *
     * @param source The document's scene.
     * @return Every motion device; borrowed.
     */
    static std::vector<const vn::robotics::workcell::MotionDevice*> motionDevicesOf(const SceneSource& source)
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

    /**
     * @brief The devices of that list that state at least one degree of freedom.
     *
     * @param devices Every motion device of the scene.
     * @return The ones a row can stand for; borrowed.
     */
    static std::vector<const vn::robotics::workcell::MotionDevice*>
    movableDevicesOf(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices)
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

    /**
     * @brief The range one degree of freedom is taught over.
     *
     * @details
     * - A bounded joint answers its own `[lower, upper]`. The model's (0, 0) pair (`isBounded()` is false) means
     *   unbounded, which a slider cannot express as a range, so the row uses the range the TYPE is taught in and writes
     *   the value back to a model that accepts any value there.
     *
     * @param dof The degree of freedom.
     * @return The row's range, in the model's unit.
     */
    [[nodiscard]] static Bounds teachingRange(const vn::robotics::kinematics::DofInfo& dof)
    {
        if (dof.isBounded()) {
            return Bounds{ .lower = dof.lower, .upper = dof.upper };
        }
        if (dof.type == vn::robotics::kinematics::DofType::PrismaticJoint) {
            return Bounds{ .lower = -10000.0, .upper = 10000.0 };
        }
        return Bounds{ .lower = -2.0 * 3.14159265358979323846, .upper = 2.0 * 3.14159265358979323846 };
    }

    /**
     * @brief Whether the rows on screen are exactly the ones a refresh found.
     *
     * @details
     * - A scene's edits replace neither its objects nor a device's joints (2.19), so the identity of the devices is
     *   the whole answer: the same devices mean the rows may stay, whatever their values became.
     *
     * @param devices The devices a rebuild would show.
     * @return true when the rows already show them.
     */
    [[nodiscard]] bool showsDevices(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices) const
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

    /// Drops every row; the widgets go once the event loop gets a turn, so a handler that started this cannot die here.
    void clearRows()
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

    /**
     * @brief Creates one group per movable device and one row per degree of freedom.
     *
     * @param devices The devices to show.
     */
    void buildRows(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices)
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

                    rows_shown_.push_back(
                      SliderInfo{ .device = group_index, .offset = offset, .label = caption, .row = row });
                }
            }
        }
        rows_->addStretch(1);
    }

    /// Writes one device's whole configuration into the document, and never leaves a refusal silent.
    void commitDevice(int device);

    /**
     * @brief Moves every row to the state's values; a refresh with the same devices.
     *
     * @param state The state posing the scene.
     */
    void syncValues(const vn::robotics::kinematics::State& state)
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

    /**
     * @brief The device one group shows.
     *
     * @param device Index into `groups_`.
     * @return The device, or null for an index a rebuild has already dropped.
     */
    [[nodiscard]] const vn::robotics::workcell::MotionDevice* groupDevice(int device) const
    {
        return device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].device
                                                                       : nullptr;
    }

    /**
     * @brief One row, or null for an index a rebuild has already dropped.
     *
     * @param slider The row index.
     * @return The row; borrowed.
     */
    [[nodiscard]] const SliderInfo* sliderInfo(int slider) const
    {
        return slider >= 0 && slider < static_cast<int>(rows_shown_.size())
                 ? &rows_shown_[static_cast<std::size_t>(slider)]
                 : nullptr;
    }

    /**
     * @brief One row, mutable.
     *
     * @param slider The row index.
     * @return The row, or null for an index a rebuild has already dropped.
     */
    [[nodiscard]] SliderInfo* sliderInfoMutable(int slider)
    {
        return slider >= 0 && slider < static_cast<int>(rows_shown_.size())
                 ? &rows_shown_[static_cast<std::size_t>(slider)]
                 : nullptr;
    }

    /**
     * @brief One joint's caption; a joint with several DoFs names the degree of freedom.
     *
     * @param joint     The joint.
     * @param dof       The degree of freedom inside the joint.
     * @param dof_count How many the joint has.
     * @return The caption a row shows.
     */
    [[nodiscard]] static QString jointLabelText(const vn::robotics::workcell::Joint& joint, std::size_t dof,
                                                std::size_t dof_count)
    {
        QString name = productText(joint.name());
        if (name.isEmpty()) {
            name = productText(vn::appfw::translate(u8"robotstudio", u8"Joint"));
        }
        return dof_count > 1 ? QStringLiteral("%1 · %2").arg(name, QString::number(static_cast<qulonglong>(dof + 1))) : name;
    }

  private:
    QLabel*                 message_{ nullptr };
    QVBoxLayout*            rows_{ nullptr };
    std::vector<Group>      groups_;
    std::vector<SliderInfo> rows_shown_;
};

inline void TeachingPanel::commitDevice(int device)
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

inline void TeachingPanel::rebuild()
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

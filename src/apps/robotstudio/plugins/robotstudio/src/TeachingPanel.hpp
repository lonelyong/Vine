#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QLocale>
#include <QSlider>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.teaching`: the scene's teaching surface, one slider per degree of freedom and one write per
 * gesture (3.8).
 *
 * @details
 * - A SCENE IS THE ONLY DOCUMENT THIS PANEL TEACHES: a scene's package stores joint values (2.7), so a slider writes
 *   content the document can save; a `.vdevpkg` stores a definition and no joint values, so building a device never
 *   jogs it. A device document therefore states that reason instead of showing rows, because a dock the user opens
 *   always says what it is for (`G4`).
 * - THE PANEL WRITES THE STATE AND NOTHING ELSE: a slider's release calls `RoboticsDocument::applyJointValues`, which is
 *   where "the joint values a scene stores are its content" is decided (2.11). The panel never touches the document's
 *   flag, signal or save policy.
 * - ONE WRITE PER GESTURE: `valueChanged` only moves the number beside the slider while the handle is down; the
 *   release writes the whole device's Q once. Keyboard and wheel steps write immediately (there is no release), and
 *   both paths write the same thing, so the document never sees a half-dragged configuration.
 * - RE-SYNCING IS NOT A REBUILD: the scene's own write announces `changed` from inside `sliderReleased`, so a refresh
 *   that finds the same device objects only moves the sliders to the state's values. Replacing the emitting widget
 *   there is the trap this rule keeps out (`C17`, `P8`).
 * - AN UNBOUNDED JOINT GETS ITS TYPE'S RANGE: the model's (0, 0) limit pair means unbounded, which a slider cannot
 *   express as a range. The editor therefore uses the reference builder's rule - the range the joint type is taught
 *   in (2π rad, or 10000 mm) - and writes the value back to a model that accepts any value on an unbounded joint.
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
        auto*  root   = new QVBoxLayout(impl<QWidget>());
        root->setContentsMargins(8, 8, 8, 8);
        root->setSpacing(6);

        message_ = new QLabel(impl<QWidget>());
        message_->setWordWrap(true);
        root->addWidget(message_);

        rows_ = new QVBoxLayout();
        rows_->setContentsMargins(0, 0, 0, 0);
        rows_->setSpacing(4);
        root->addLayout(rows_);
        root->addStretch(1);

        rebuild();
    }

  public:
    /// Motion devices this panel shows a slider for.
    int deviceCount() const
    {
        return static_cast<int>(groups_.size());
    }

    /// Sliders (= degrees of freedom) across all devices.
    int sliderCount() const
    {
        return static_cast<int>(sliders_.size());
    }

    /// The sentence shown instead of the rows; empty while the panel shows sliders.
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

    /// The name of one slider's joint.
    QString jointLabel(int slider) const
    {
        return slider >= 0 && slider < static_cast<int>(sliders_.size()) ? sliders_[static_cast<std::size_t>(slider)].label
                                                                         : QString();
    }

    /// The joint value the slider currently stands for.
    double sliderValue(int slider) const
    {
        if (slider < 0 || slider >= static_cast<int>(sliders_.size())) {
            return 0.0;
        }
        const SliderInfo& info = sliders_[static_cast<std::size_t>(slider)];
        return valueOf(info, info.slider->value());
    }

    /**
     * @brief Moves a slider the way a user would, and applies it.
     *
     * @param slider The slider index.
     * @param value  The joint value to stand for; clamped to the joint's range.
     */
    void setJointValue(int slider, double value)
    {
        if (slider < 0 || slider >= static_cast<int>(sliders_.size())) {
            return;
        }
        const SliderInfo& info = sliders_[static_cast<std::size_t>(slider)];
        info.slider->setValue(positionOf(info, value)); // emits valueChanged, which applies because no drag is down
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override
    {
        // A pose another surface wrote (a command, a home move, an IK solve) must move the sliders too. Syncing only
        // writes slider positions under `updating_`, so this is safe from inside a slider's own signal.
        RoboticsDocument* document = this->document();
        if (document == nullptr || groups_.empty()) {
            return;
        }
        const SceneSource source = document->sceneSource();
        if (source.state != nullptr) {
            syncValues(*source.state);
        }
    }

  private:
    /// The slider resolution: enough for a joint range without pretending to be an editor.
    static constexpr int kSteps = 10000;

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
        /// The joint's bounds, in the model's units.
        double lower{ 0.0 };
        double upper{ 1.0 };
        /// The joint's caption.
        QString label;
        QSlider* slider{ nullptr };
        QLabel*  value{ nullptr };
    };

    /**
     * @brief The motion devices of one scene, in the order the document lists them.
     *
     * @param source The document's scene.
     * @return Devices with at least one degree of freedom; borrowed.
     */
    static std::vector<const vn::robotics::workcell::MotionDevice*> motionDevicesOf(const SceneSource& source)
    {
        std::vector<const vn::robotics::workcell::MotionDevice*> devices;
        for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
            const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(object);
            if (motion != nullptr && !motion->lowerBounds().empty()) {
                devices.push_back(motion);
            }
        }
        return devices;
    }

    /**
     * @brief Whether the devices on screen are exactly the ones a refresh found.
     *
     * @details
     * - A scene's edits replace neither its objects nor a device's joints (2.19), so the identity of the devices is
     *   the whole answer: the same devices mean the rows may stay, whatever their content became.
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
        sliders_.clear();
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
     * @brief Creates one group per device and one slider row per degree of freedom.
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

            const vn::robotics::kinematics::Q& lower = device->lowerBounds();
            const vn::robotics::kinematics::Q& upper = device->upperBounds();
            std::size_t                        offset = 0;
            for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device->joints()) {
                if (joint == nullptr || joint->dofInfos().empty()) {
                    continue; // a fixed joint is a frame, not a degree of freedom
                }
                for (std::size_t dof = 0; dof < joint->dofInfos().size() && offset < lower.size(); ++dof, ++offset) {
                    // An unbounded joint has the model's (0, 0) sentinel; a slider still needs a range, so the editor
                    // uses the range its TYPE is taught in (the reference builder's rule), not a zero-width one.
                    double lo = lower[offset];
                    double hi = upper[offset];
                    if (!(lo < hi)) {
                        if (joint->dofInfos()[dof].type == vn::robotics::kinematics::DofType::RevoluteJoint) {
                            lo = -2.0 * 3.14159265358979323846;
                            hi = 2.0 * 3.14159265358979323846;
                        }
                        else {
                            lo = -10000.0;
                            hi = 10000.0;
                        }
                    }
                    addSliderRow(group_index, offset, lo, hi, jointLabelText(*joint, dof, joint->dofInfos().size()));
                }
            }
        }
    }

    /**
     * @brief Adds one "joint name + slider + value" row.
     *
     * @param device The group this slider belongs to.
     * @param offset The index of this degree of freedom in the device's Q.
     * @param lower  The lower bound.
     * @param upper  The upper bound.
     * @param label  The joint's caption.
     */
    void addSliderRow(int device, std::size_t offset, double lower, double upper, const QString& label)
    {
        auto* row = new QWidget(impl<QWidget>());
        auto* box = new QHBoxLayout(row);
        box->setContentsMargins(0, 0, 0, 0);
        box->setSpacing(6);

        auto* name = new QLabel(label, row);
        name->setMinimumWidth(140);
        box->addWidget(name);

        auto* slider = new QSlider(Qt::Horizontal, row);
        slider->setRange(0, kSteps);
        box->addWidget(slider, 1);

        auto* value = new QLabel(row);
        value->setMinimumWidth(80);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        box->addWidget(value);

        rows_->addWidget(row);
        sliders_.push_back(SliderInfo{ .device = device,
                                       .offset = offset,
                                       .lower  = lower,
                                       .upper  = std::max(lower, upper),
                                       .label  = label,
                                       .slider = slider,
                                       .value  = value });

        // A row is identified by its widget, not by an index: an index would name a different slider after a rebuild
        // that is waiting for the event loop (see clearRows).
        QObject::connect(slider, &QSlider::valueChanged, slider, [this, slider](int position) { onSliderMoved(slider, position); });
        QObject::connect(slider, &QSlider::sliderReleased, slider, [this, slider]() { onSliderReleased(slider); });
    }

    /**
     * @brief Follows a slider: the number always moves, the write waits for the end of a drag.
     *
     * @param slider   The slider that moved.
     * @param position Its new position.
     */
    void onSliderMoved(QSlider* slider, int position)
    {
        const int index = indexOfSlider(slider);
        if (index < 0) {
            return;
        }
        SliderInfo& info = sliders_[static_cast<std::size_t>(index)];
        info.value->setText(valueText(valueOf(info, position)));
        if (updating_ || slider->isSliderDown()) {
            return; // a programmatic sync is not a user's move; a drag writes on release, once
        }
        commit(info.device);
    }

    /**
     * @brief Writes the device once a drag ended.
     *
     * @param slider The slider whose handle was released.
     */
    void onSliderReleased(QSlider* slider)
    {
        const int index = indexOfSlider(slider);
        if (index < 0 || updating_) {
            return;
        }
        commit(sliders_[static_cast<std::size_t>(index)].device);
    }

    /**
     * @brief Writes one device's whole configuration into the document.
     *
     * @param device Index into `groups_`.
     */
    void commit(int device)
    {
        RoboticsDocument*                                      document = this->document();
        const vn::robotics::workcell::MotionDevice*         target =
          device >= 0 && device < static_cast<int>(groups_.size()) ? groups_[static_cast<std::size_t>(device)].device : nullptr;
        if (document == nullptr || target == nullptr) {
            return;
        }

        vn::robotics::kinematics::Q q;
        for (const SliderInfo& info : sliders_) {
            if (info.device == device) {
                q.push_back(valueOf(info, info.slider->value()));
            }
        }
        const kit::EditResult result = document->applyJointValues(*target, q);
        if (!result.ok) {
            VN_LOGW("robotstudio: posing '{}' was refused: {}", target->name().as_std_str(), result.reason.as_std_str());
        }
    }

    /**
     * @brief Moves every slider to the state's values; a refresh with the same devices.
     */
    void syncValues(const vn::robotics::kinematics::State& state)
    {
        updating_ = true;
        for (SliderInfo& info : sliders_) {
            const auto* device = info.device >= 0 && info.device < static_cast<int>(groups_.size())
                                   ? groups_[static_cast<std::size_t>(info.device)].device
                                   : nullptr;
            if (device == nullptr) {
                continue;
            }
            const vn::robotics::kinematics::Q current = device->getQ(state);
            if (info.offset < current.size()) {
                info.slider->setValue(positionOf(info, current[info.offset]));
            }
            info.value->setText(valueText(valueOf(info, info.slider->value())));
        }
        updating_ = false;
    }

    /// The slider's index, or -1 when its row is already gone.
    [[nodiscard]] int indexOfSlider(const QSlider* slider) const
    {
        for (std::size_t index = 0; index < sliders_.size(); ++index) {
            if (sliders_[index].slider == slider) {
                return static_cast<int>(index);
            }
        }
        return -1;
    }

    /// The joint value one slider position stands for.
    [[nodiscard]] static double valueOf(const SliderInfo& info, int position)
    {
        return info.lower + (info.upper - info.lower) * (static_cast<double>(position) / static_cast<double>(kSteps));
    }

    /// The slider position one joint value stands for.
    [[nodiscard]] static int positionOf(const SliderInfo& info, double value)
    {
        if (info.upper <= info.lower) {
            return 0;
        }
        const double t = std::clamp((value - info.lower) / (info.upper - info.lower), 0.0, 1.0);
        return static_cast<int>(std::lround(t * static_cast<double>(kSteps)));
    }

    /// The number beside a slider.
    [[nodiscard]] static QString valueText(double value)
    {
        const QLocale locale;
        return locale.toString(value, 'f', 3);
    }

    /**
     * @brief One joint's caption; a joint with several DoFs names the degree of freedom.
     *
     * @param joint      The joint.
     * @param dof        The degree of freedom inside the joint.
     * @param dof_count  How many the joint has.
     * @return The caption a row shows.
     */
    [[nodiscard]] static QString jointLabelText(const vn::robotics::workcell::Joint& joint, std::size_t dof, std::size_t dof_count)
    {
        QString name = productText(joint.name());
        if (name.isEmpty()) {
            name = productText(vn::appfw::translate(u8"robotstudio", u8"Joint"));
        }
        return dof_count > 1 ? QStringLiteral("%1 · %2").arg(name, QString::number(static_cast<qulonglong>(dof + 1))) : name;
    }

  private:
    QLabel*               message_{ nullptr };
    QVBoxLayout*          rows_{ nullptr };
    std::vector<Group>    groups_;
    std::vector<SliderInfo> sliders_;
    /// Set while the sliders are being moved to the state's values: a sync is not a user's move.
    bool                  updating_{ false };
};

inline void TeachingPanel::rebuild()
{
    RoboticsDocument* document = this->document();
    // Teaching poses a scene: its package stores the joint values a slider writes, and a device definition stores none
    // (2.7). A device document states why it has no rows instead of offering sliders whose values could not be saved.
    const bool is_scene = document != nullptr && document->workcell() != nullptr;

    SceneSource source;
    if (is_scene) {
        source = document->sceneSource();
    }
    const std::vector<const vn::robotics::workcell::MotionDevice*> devices = motionDevicesOf(source);

    // The scene's own write announces `changed` from inside a slider's `sliderReleased`; the same devices must not
    // replace the slider that is emitting, so only a different device set rebuilds the rows (`C17`, `P8`).
    if (!showsDevices(devices)) {
        clearRows();
        buildRows(devices);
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
    if (groups_.empty()) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No motion device in this scene")));
        message_->show();
        return;
    }
    message_->hide();

    if (source.state != nullptr) {
        syncValues(*source.state);
    }
}

} // namespace robotstudio

#include "TeachingPanel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

#include <QComboBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Quaternion.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/DofInfo.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/SerialKinematics.hpp>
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

namespace
{

constexpr double kPi = std::numbers::pi;
/// The end-effector rows' translation range in the model's millimetres; the rows are coarse, an entry is exact.
constexpr double kTranslationRange = 5000.0;

/// One pose row's caption and whether it states an angle.
struct PoseRow {
    const char* caption;
    bool        angular;
};

/// X, Y, Z, RX, RY, RZ: a position then a rotation, the order every pose surface states.
constexpr std::array<PoseRow, 6> kPoseRows{
    PoseRow{ "X", false }, PoseRow{ "Y", false }, PoseRow{ "Z", false },
    PoseRow{ "RX", true }, PoseRow{ "RY", true }, PoseRow{ "RZ", true },
};

/// The transform a ZYX triple states: R = Rz(yaw) * Ry(pitch) * Rx(roll).
vn::math::Isometry3d poseFromZyx(const std::array<double, 6>& values)
{
    const vn::math::Quatd qz(values[5], vn::math::Vec3d::unitZ());
    const vn::math::Quatd qy(values[4], vn::math::Vec3d::unitY());
    const vn::math::Quatd qx(values[3], vn::math::Vec3d::unitX());
    return vn::math::Isometry3d(vn::math::Point3d(values[0], values[1], values[2]), qz * qy * qx);
}

/// X, Y, Z, roll, pitch, yaw of a transform; the inverse of poseFromZyx().
std::array<double, 6> poseComponents(const vn::math::Isometry3d& pose)
{
    const auto   rotation = vn::math::rotate3x3(pose.rotation);
    const double pitch    = std::asin(std::clamp(-rotation(2, 0), -1.0, 1.0));
    const double yaw      = std::atan2(rotation(1, 0), rotation(0, 0));
    const double roll     = std::atan2(rotation(2, 1), rotation(2, 2));
    return { pose.translation.x, pose.translation.y, pose.translation.z, roll, pitch, yaw };
}

/// The index of the solution closest to the current state; the first one when there is nothing to compare.
std::size_t nearestIndex(const std::vector<vn::robotics::kinematics::Q>& solutions,
                         const vn::robotics::kinematics::Q&               current)
{
    std::size_t best   = 0;
    double      best_d = std::numeric_limits<double>::infinity();
    for (std::size_t index = 0; index < solutions.size(); ++index) {
        const auto&     solution = solutions[index];
        const std::size_t count  = std::min(solution.size(), current.size());
        double            distance = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            const double delta = solution[i] - current[i];
            distance += delta * delta;
        }
        if (distance < best_d) {
            best_d = distance;
            best   = index;
        }
    }
    return best;
}

/// One solution as a combo label, every joint value in the unit its degree of freedom is taught in.
QString solutionLabel(std::size_t index, const vn::robotics::kinematics::Q& q,
                      const vn::robotics::kinematics::SerialKinematics& kinematics)
{
    QStringList values;
    for (std::size_t i = 0; i < q.size(); ++i) {
        const vn::robotics::kinematics::DofType type =
          i < kinematics.dofs().size() ? kinematics.dofs()[i] : vn::robotics::kinematics::DofType::RevoluteJoint;
        values.append(jointUnits(type).text(q[i]));
    }
    return QStringLiteral("%1. [ %2 ]")
      .arg(static_cast<qulonglong>(index + 1))
      .arg(values.join(QStringLiteral(", ")));
}

/// One degree of freedom's caption: its ordinal inside its device, so every device's rows read 1..n whatever the
/// definition names its joints.
QString dofLabel(std::size_t ordinal)
{
    return productText(vn::appfw::translate(u8"robotstudio", u8"DoF %1")).arg(static_cast<qulonglong>(ordinal));
}

/// One section's header: the bold name that states it, and - beside it - the rule that separates it from what precedes.
struct SectionHeader {
    QWidget* widget{ nullptr };
    QLabel*  name{ nullptr };
    QFrame*  rule{ nullptr };
};

/**
 * @brief Builds one section's header: its name, and the rule that marks where the section starts.
 *
 * @details
 * - ONE SHAPE, TWO USES: a device's group and a block inside it (the IK solutions under the pose rows) open the same
 *   way, so a workcell with several devices reads as sections of sections rather than one run of rows.
 * - A RULE IS PRESENT WHEN IT SEPARATES SOMETHING: the only device needs no line above it (`G8`).
 *
 * @param parent     The widget the header belongs to.
 * @param text       The name the section states.
 * @param with_rule  Whether the name is followed by the separating rule.
 * @return The header's widget, its name and its rule; the rule is null when @p with_rule is false.
 */
SectionHeader makeSectionHeader(QWidget* parent, const QString& text, bool with_rule)
{
    SectionHeader header;
    header.widget = new QWidget(parent);

    auto* layout = new QHBoxLayout(header.widget);
    layout->setContentsMargins(0, 6, 0, 0);
    layout->setSpacing(8);

    header.name = new QLabel(text, header.widget);
    QFont font  = header.name->font();
    font.setBold(true);
    header.name->setFont(font);
    layout->addWidget(header.name);

    if (with_rule) {
        header.rule = new QFrame(header.widget);
        header.rule->setFrameShape(QFrame::HLine);
        header.rule->setFrameShadow(QFrame::Sunken);
        layout->addWidget(header.rule, 1);
    }
    return header;
}

} // namespace

TeachingPanel::TeachingPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // Row titles share one width so the drop-downs of every labelled row line up; it is measured from the widest label
    // in the installed language, so a translation that is longer still fits.
    const int title_width =
      impl<QWidget>()->fontMetrics().horizontalAdvance(
        productText(vn::appfw::translate(u8"robotstudio", u8"End-Effector Teaching"))) +
      8;

    mode_row_ = new QWidget(impl<QWidget>());
    {
        auto* layout = new QHBoxLayout(mode_row_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        auto* label = new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"Mode")), mode_row_);
        label->setFixedWidth(title_width);
        mode_picker_ = new QComboBox(mode_row_);
        mode_picker_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"Joint Teaching")),
                              static_cast<int>(Mode::Joint));
        mode_picker_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"End-Effector Teaching")),
                              static_cast<int>(Mode::EndEffector));
        layout->addWidget(label);
        layout->addWidget(mode_picker_, 1);
        root->addWidget(mode_row_);
    }

    reference_row_ = new QWidget(impl<QWidget>());
    {
        auto* layout = new QHBoxLayout(reference_row_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        auto* label = new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"Reference Frame")),
                                 reference_row_);
        label->setFixedWidth(title_width);
        reference_ = new QComboBox(reference_row_);
        layout->addWidget(label);
        layout->addWidget(reference_, 1);
        reference_row_->setVisible(false);
        root->addWidget(reference_row_);
    }

    // The controls above the rows are a block of their own: the rule says where the teaching rows begin, so the mode and
    // reference pickers do not read as the first two rows of a device.
    controls_divider_ = new QFrame(impl<QWidget>());
    controls_divider_->setFrameShape(QFrame::HLine);
    controls_divider_->setFrameShadow(QFrame::Sunken);
    root->addWidget(controls_divider_);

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

    home_row_ = new QWidget(impl<QWidget>());
    {
        auto* layout = new QHBoxLayout(home_row_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        set_home_ = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Set as Home")), home_row_);
        go_home_  = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Go Home")), home_row_);
        layout->addStretch(1);
        layout->addWidget(set_home_);
        layout->addWidget(go_home_);
        layout->addStretch(1);
        root->addWidget(home_row_);
    }

    QObject::connect(mode_picker_, QOverload<int>::of(&QComboBox::currentIndexChanged), mode_picker_,
                     [this](int index) { modeChanged(index); });
    QObject::connect(reference_, QOverload<int>::of(&QComboBox::currentIndexChanged), reference_,
                     [this](int index) { referenceFrameChanged(index); });
    QObject::connect(set_home_, &QPushButton::clicked, set_home_, [this](bool) { setAsHome(); });
    QObject::connect(go_home_, &QPushButton::clicked, go_home_, [this](bool) { goHome(); });

    rebuild();
}

void TeachingPanel::setJointValue(int slider, double value)
{
    RowInfo* info = rowInfoMutable(slider);
    if (info == nullptr) {
        return;
    }
    info->row->setValue(value);
    info->row->commit();
}

void TeachingPanel::setEndEffectorMode(bool end)
{
    mode_picker_->setCurrentIndex(static_cast<int>(end ? Mode::EndEffector : Mode::Joint));
}

void TeachingPanel::setEndPose(int device, const std::array<double, 6>& pose)
{
    if (mode_ != Mode::EndEffector || device < 0 || device >= static_cast<int>(groups_.size())) {
        return;
    }
    for (RowInfo& info : rows_shown_) {
        if (info.device == device) {
            info.row->setValue(pose[info.index]);
        }
    }
    commitEnd(device);
}

void TeachingPanel::selectEndSolution(int device, int solution)
{
    if (device < 0 || device >= static_cast<int>(groups_.size())) {
        return;
    }
    QComboBox* combo = groups_[static_cast<std::size_t>(device)].solutions;
    if (combo != nullptr && solution >= 0 && solution < combo->count()) {
        combo->setCurrentIndex(solution);
    }
}

void TeachingPanel::setReferenceFrameIndex(int index)
{
    if (index >= 0 && index < reference_->count()) {
        reference_->setCurrentIndex(index);
    }
}

void TeachingPanel::setAsHome()
{
    const vn::robotics::workcell::MotionDevice* motion = selectedMotionDevice();
    if (motion == nullptr) {
        report(vn::appfw::translate(u8"robotstudio", u8"Select a motion device to set its home"));
        return;
    }
    const vn::appfw::CommandArguments arguments = vn::appfw::CommandArguments::fromValues(
      { { vn::String(u8"device"), vn::appfw::CommandValue(motion->name()) } });
    static_cast<void>(runEdit(vn::String(u8"set_home"), arguments));
}

void TeachingPanel::goHome()
{
    const vn::robotics::workcell::MotionDevice* motion = selectedMotionDevice();
    if (motion == nullptr) {
        report(vn::appfw::translate(u8"robotstudio", u8"Select a motion device to go home"));
        return;
    }
    const vn::robotics::kinematics::Q& home = motion->homeQ();
    if (home.empty()) {
        report(vn::appfw::translate(u8"robotstudio", u8"This device has no home configuration"));
        return;
    }
    applyQ(*motion, home, JointWrite::Commit);
}

void TeachingPanel::modeChanged(int index)
{
    const Mode next = index == static_cast<int>(Mode::EndEffector) ? Mode::EndEffector : Mode::Joint;
    if (next == mode_) {
        return;
    }
    mode_ = next;
    rebuild();
}

void TeachingPanel::referenceFrameChanged(int index)
{
    (void)index;
    if (mode_ != Mode::EndEffector) {
        return;
    }
    // The listed solutions are poses of the old frame's target; another frame makes them a different question.
    for (Group& group : groups_) {
        group.solutions_q.clear();
        if (group.solutions != nullptr) {
            const QSignalBlocker blocker(group.solutions);
            group.solutions->clear();
        }
        if (group.solution_row != nullptr) {
            group.solution_row->hide();
        }
    }

    RoboticsDocument* document = this->document();
    if (document == nullptr) {
        return;
    }
    const SceneSource source = document->sceneSource();
    if (source.state != nullptr && !rows_shown_.empty()) {
        syncValues(*source.state);
    }
}

void TeachingPanel::onViewStateChanged()
{
    // A pose another surface wrote (a command, a home move, an IK solve) must move the rows too. A move stops a
    // pending write and never commits, so this is safe from inside a row's own signal.
    RoboticsDocument* document = this->document();
    if (document != nullptr && !rows_shown_.empty()) {
        const SceneSource source = document->sceneSource();
        if (source.state != nullptr) {
            syncValues(*source.state);
        }
    }
    updateHomeButtons();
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
    return Bounds{ .lower = -2.0 * kPi, .upper = 2.0 * kPi };
}

bool TeachingPanel::showsDevices(const std::vector<const vn::robotics::workcell::MotionDevice*>& devices) const
{
    if (rows_mode_ != mode_ || devices.size() != groups_.size()) {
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
    rows_mode_ = mode_;

    for (const vn::robotics::workcell::MotionDevice* motion : devices) {
        const int group_index = static_cast<int>(groups_.size());

        QString caption = productText(motion->name());
        if (mode_ == Mode::EndEffector) {
            if (const vn::raw_ptr<vn::robotics::kinematics::Frame> end = motion->getEnd(0)) {
                caption = QStringLiteral("%1 → %2").arg(caption, productText(end->name()));
            }
        }

        // A group opens with its device's name; once there is more than one, a rule beside the name marks where that
        // device's rows start, so a workcell reads as sections instead of one run of rows.
        const SectionHeader header = makeSectionHeader(impl<QWidget>(), caption, devices.size() > 1);
        rows_->addWidget(header.widget);

        Group group;
        group.label  = header.name;
        group.rule   = header.rule;
        group.device = motion;
        groups_.push_back(std::move(group));

        if (mode_ == Mode::EndEffector) {
            buildEndRows(group_index, *motion);
        }
        else {
            buildJointRows(group_index, *motion);
        }
    }

    // ONE VALUE COLUMN: a field sized by its own range is as wide as its unit needs, which differs between a pose
    // group's millimetres and its degrees; the widest row on screen states the width and every row follows, so the
    // grooves and the readouts line up across rows and across devices.
    int value_width = 0;
    for (const RowInfo& info : rows_shown_) {
        value_width = std::max(value_width, info.row->valueWidth());
    }
    for (const RowInfo& info : rows_shown_) {
        info.row->setValueWidth(value_width);
    }

    rows_->addStretch(1);
}

void TeachingPanel::buildJointRows(int device, const vn::robotics::workcell::MotionDevice& motion)
{
    // The Q offset is the flattened `Device::joints()` order `getQ` / `setQ` use: a fixed joint owns no slot, so it
    // does not advance the offset. The BOUNDS come from the joint being walked, never from a second list, so a
    // branched definition's flattened order and one chain's order cannot disagree about which range is which. The
    // CAPTION is the row's ordinal inside the device, so the rows read as a sequence (`DoF 1`, `DoF 2`, ...).
    std::size_t offset  = 0;
    std::size_t ordinal = 0;
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : motion.joints()) {
        if (joint == nullptr) {
            continue;
        }
        const std::vector<vn::robotics::kinematics::DofInfo>& dofs = joint->dofInfos();
        for (std::size_t dof = 0; dof < dofs.size(); ++dof, ++offset, ++ordinal) {
            const QString caption = dofLabel(ordinal + 1);
            const Bounds  bounds  = teachingRange(dofs[dof]);

            auto* row = new JointSlider(impl<QWidget>());
            row->setJoint(caption, jointUnits(dofs[dof].type), bounds.lower, bounds.upper);
            // A drag poses the picture live and commits once on release: the row states both halves of the gesture,
            // and the panel turns each into the document's own answer (2.30).
            row->on_preview = [this, device](double) { previewJoint(device); };
            row->on_commit  = [this, device](double) { commitJoint(device); };
            rows_->addWidget(row);

            rows_shown_.push_back(RowInfo{ .device = device, .index = offset, .label = caption, .row = row });
        }
    }
}

void TeachingPanel::buildEndRows(int device, const vn::robotics::workcell::MotionDevice& motion)
{
    const vn::raw_ptr<vn::robotics::kinematics::Frame>              end      = motion.getEnd(0);
    const vn::raw_ptr<const vn::robotics::kinematics::SerialKinematics> kinematics = motion.kinematics();
    const vn::raw_ptr<const vn::robotics::kinematics::IKSolver>       solver =
      kinematics != nullptr ? kinematics->ikSolver() : nullptr;
    const bool has_ik = end != nullptr && solver != nullptr && kinematics->ikSolverType() !=
                                                                   vn::robotics::kinematics::IKSolverType::None &&
                        solver->isValid();

    if (!has_ik) {
        const vn::String sentence = end == nullptr
                                      ? vn::appfw::translate(u8"robotstudio", u8"This device has no end frame")
                                      : vn::appfw::translate(u8"robotstudio",
                                                             u8"This device has no inverse-kinematics solver");
        auto* note = new QLabel(productText(sentence), impl<QWidget>());
        note->setWordWrap(true);
        rows_->addWidget(note);
        groups_[static_cast<std::size_t>(device)].note     = note;
        groups_[static_cast<std::size_t>(device)].noteText = productText(sentence);
    }

    for (std::size_t component = 0; component < kPoseRows.size(); ++component) {
        const PoseRow& spec   = kPoseRows[component];
        const Bounds   bounds = spec.angular ? Bounds{ .lower = -kPi, .upper = kPi }
                                             : Bounds{ .lower = -kTranslationRange, .upper = kTranslationRange };
        const UnitSpec units  = jointUnits(spec.angular ? vn::robotics::kinematics::DofType::RevoluteJoint
                                                        : vn::robotics::kinematics::DofType::PrismaticJoint);

        const QString caption = QString::fromLatin1(spec.caption);
        auto*         row     = new JointSlider(impl<QWidget>());
        row->setJoint(caption, units, bounds.lower, bounds.upper);
        row->setEnabled(has_ik);
        row->on_commit = [this, device](double) { commitEnd(device); };
        rows_->addWidget(row);

        rows_shown_.push_back(RowInfo{ .device = device, .index = component, .label = caption, .row = row });
    }

    if (!has_ik) {
        return;
    }

    // The solutions are a block of their own under the pose rows: a caption beside the combo would squeeze the one
    // surface that has to state six joint values, and it would not line up with the pose rows' caption column.
    auto* solution_row    = new QWidget(impl<QWidget>());
    auto* solution_layout = new QVBoxLayout(solution_row);
    solution_layout->setContentsMargins(0, 0, 0, 0);
    solution_layout->setSpacing(4);
    auto* combo = new QComboBox(solution_row);
    solution_layout->addWidget(makeSectionHeader(
                                 solution_row, productText(vn::appfw::translate(u8"robotstudio", u8"IK solutions")), true)
                                 .widget);
    solution_layout->addWidget(combo);
    solution_row->hide();
    rows_->addWidget(solution_row);

    groups_[static_cast<std::size_t>(device)].solution_row = solution_row;
    groups_[static_cast<std::size_t>(device)].solutions    = combo;

    QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), combo, [this, device](int index) {
        if (index < 0 || device < 0 || device >= static_cast<int>(groups_.size())) {
            return;
        }
        const std::vector<vn::robotics::kinematics::Q>& solutions = groups_[static_cast<std::size_t>(device)].solutions_q;
        if (index >= static_cast<int>(solutions.size())) {
            return;
        }
        if (const vn::robotics::workcell::MotionDevice* motion = groupDevice(device)) {
            applyQ(*motion, solutions[static_cast<std::size_t>(index)], JointWrite::Commit);
        }
    });
}

void TeachingPanel::commitJoint(int device)
{
    RoboticsDocument*                            document = this->document();
    const vn::robotics::workcell::MotionDevice* target   = groupDevice(device);
    if (document == nullptr || target == nullptr) {
        return;
    }

    vn::robotics::kinematics::Q q;
    for (const RowInfo& info : rows_shown_) {
        if (info.device == device) {
            q.push_back(info.row->value());
        }
    }
    applyQ(*target, q, JointWrite::Commit);
}

void TeachingPanel::previewJoint(int device)
{
    RoboticsDocument*                            document = this->document();
    const vn::robotics::workcell::MotionDevice* target   = groupDevice(device);
    if (document == nullptr || target == nullptr) {
        return;
    }

    vn::robotics::kinematics::Q q;
    for (const RowInfo& info : rows_shown_) {
        if (info.device == device) {
            q.push_back(info.row->value());
        }
    }
    applyQ(*target, q, JointWrite::Preview);
}

void TeachingPanel::commitEnd(int device)
{
    RoboticsDocument*                            document = this->document();
    const vn::robotics::workcell::MotionDevice* target   = groupDevice(device);
    if (document == nullptr || target == nullptr) {
        return;
    }
    const SceneSource                          source = document->sceneSource();
    const vn::robotics::kinematics::State*     state  = source.state;
    const vn::robotics::kinematics::Frame*     end    = target->getEnd(0);
    const vn::robotics::kinematics::Frame*     ref    = currentReferenceFrame();
    const vn::raw_ptr<const vn::robotics::kinematics::SerialKinematics> kinematics = target->kinematics();
    if (state == nullptr || end == nullptr || ref == nullptr || kinematics == nullptr) {
        return;
    }

    std::array<double, 6> values{};
    for (const RowInfo& info : rows_shown_) {
        if (info.device == device) {
            values[info.index] = info.row->value();
        }
    }

    // The rows state the end pose in the reference frame; IK runs in the device's base frame.
    const vn::math::Isometry3d pose_in_ref = poseFromZyx(values);
    const vn::math::Isometry3d ref_in_base =
      vn::robotics::kinematics::Frame::frameInFrame(ref, target->baseFrame(), *state);
    const vn::robotics::kinematics::Q current = target->getQ(*state);

    const std::vector<vn::robotics::kinematics::Q> solutions = kinematics->solveIK(ref_in_base * pose_in_ref, current);
    if (solutions.empty()) {
        report(vn::appfw::translate(u8"robotstudio", u8"No inverse-kinematics solution reaches that pose"));
        syncValues(*state);
        return;
    }

    fillSolutions(device, solutions);
    applyQ(*target, solutions[nearestIndex(solutions, current)], JointWrite::Commit);
}

void TeachingPanel::applyQ(const vn::robotics::workcell::MotionDevice& device, const vn::robotics::kinematics::Q& q,
                           JointWrite write)
{
    RoboticsDocument* document = this->document();
    if (document == nullptr) {
        return;
    }
    const kit::EditResult result = document->applyJointValues(device, q, write);
    if (!result.ok && write == JointWrite::Commit) {
        // Never silent (2.13), and never a row standing for a value the document does not hold. A preview stays quiet:
        // the release states the same write, and that is where a gesture reports its refusal.
        report(vn::appfw::translate(u8"robotstudio", u8"Posing the scene was refused: ") + result.reason);
    }
    // The document may have announced the change already; a silent no-op or a refusal still has to match the state.
    const SceneSource source = document->sceneSource();
    if (source.state != nullptr) {
        syncValues(*source.state);
    }
}

void TeachingPanel::syncValues(const vn::robotics::kinematics::State& state)
{
    if (rows_mode_ != mode_) {
        return;
    }
    if (mode_ == Mode::EndEffector) {
        for (int device = 0; device < static_cast<int>(groups_.size()); ++device) {
            syncEndRows(device, state);
        }
        return;
    }
    for (const RowInfo& info : rows_shown_) {
        // The row the hand holds states its own value: a sync must never pull the handle back mid-drag (2.30).
        if (info.row->isDragging()) {
            continue;
        }
        const vn::robotics::workcell::MotionDevice* device = groupDevice(info.device);
        if (device == nullptr) {
            continue;
        }
        const vn::robotics::kinematics::Q current = device->getQ(state);
        if (info.index < current.size()) {
            info.row->setValue(current[info.index]);
        }
    }
}

void TeachingPanel::syncEndRows(int device, const vn::robotics::kinematics::State& state)
{
    const vn::robotics::workcell::MotionDevice* device_entry = groupDevice(device);
    const vn::robotics::kinematics::Frame*      end          = device_entry != nullptr ? device_entry->getEnd(0) : nullptr;
    const vn::robotics::kinematics::Frame*      ref          = currentReferenceFrame();
    if (device_entry == nullptr || end == nullptr || ref == nullptr) {
        return;
    }

    const vn::math::Isometry3d pose   = vn::robotics::kinematics::Frame::frameInFrame(end, ref, state);
    const std::array<double, 6> values = poseComponents(pose);
    for (const RowInfo& info : rows_shown_) {
        if (info.device == device && !info.row->isDragging()) {
            info.row->setValue(values[info.index]);
        }
    }
}

void TeachingPanel::fillSolutions(int device, const std::vector<vn::robotics::kinematics::Q>& solutions)
{
    if (device < 0 || device >= static_cast<int>(groups_.size())) {
        return;
    }
    Group& group      = groups_[static_cast<std::size_t>(device)];
    group.solutions_q = solutions;
    if (group.solutions == nullptr || group.solution_row == nullptr) {
        return;
    }

    const vn::robotics::workcell::MotionDevice*              motion     = group.device;
    const vn::raw_ptr<const vn::robotics::kinematics::SerialKinematics> kinematics = motion != nullptr ? motion->kinematics() : nullptr;
    RoboticsDocument*                                        document   = this->document();
    vn::robotics::kinematics::Q                              current;
    if (motion != nullptr && document != nullptr) {
        current = motion->getQ(document->state());
    }

    const QSignalBlocker blocker(group.solutions);
    group.solutions->clear();
    for (std::size_t index = 0; index < solutions.size(); ++index) {
        group.solutions->addItem(kinematics != nullptr ? solutionLabel(index, solutions[index], *kinematics)
                                                       : QString::number(static_cast<qulonglong>(index + 1)));
    }
    group.solutions->setCurrentIndex(static_cast<int>(nearestIndex(solutions, current)));
    group.solution_row->show();
}

void TeachingPanel::rebuildReferenceFrames(const SceneSource& source)
{
    const vn::robotics::kinematics::Frame* previous = currentReferenceFrame();

    const QSignalBlocker blocker(reference_);
    reference_->clear();
    reference_frames_.clear();

    if (source.root != nullptr) {
        reference_->addItem(productText(vn::appfw::translate(u8"robotstudio", u8"World")));
        reference_frames_.push_back(source.root);
    }
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        if (object == nullptr) {
            continue;
        }
        reference_->addItem(productText(object->name()));
        reference_frames_.push_back(object->baseFrame());
    }

    int selected = 0;
    for (int index = 0; index < static_cast<int>(reference_frames_.size()); ++index) {
        if (reference_frames_[static_cast<std::size_t>(index)] == previous) {
            selected = index;
            break;
        }
    }
    if (!reference_frames_.empty()) {
        reference_->setCurrentIndex(selected);
    }
}

void TeachingPanel::updateSceneControls(bool is_scene)
{
    mode_row_->setVisible(is_scene);
    controls_divider_->setVisible(is_scene);
    home_row_->setVisible(is_scene);
    reference_row_->setVisible(is_scene && mode_ == Mode::EndEffector);
}

void TeachingPanel::updateHomeButtons()
{
    const bool has_subject = selectedMotionDevice() != nullptr;
    set_home_->setEnabled(has_subject);
    go_home_->setEnabled(has_subject);
}

const vn::robotics::workcell::MotionDevice* TeachingPanel::selectedMotionDevice()
{
    SceneRenderView* view = this->view();
    if (view == nullptr) {
        return nullptr;
    }
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected = view->selectedObject();
    const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(selected);
    if (motion == nullptr) {
        return nullptr;
    }
    RoboticsDocument* document = this->document();
    if (document == nullptr) {
        return nullptr;
    }
    // A selection left over from another document names nothing here.
    const SceneSource source = document->sceneSource();
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        if (object == motion) {
            return motion;
        }
    }
    return nullptr;
}

const vn::robotics::kinematics::Frame* TeachingPanel::currentReferenceFrame() const
{
    const int index = reference_->currentIndex();
    return index >= 0 && index < static_cast<int>(reference_frames_.size())
             ? reference_frames_[static_cast<std::size_t>(index)]
             : nullptr;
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

    updateSceneControls(is_scene);
    rebuildReferenceFrames(source);

    // The scene's own write announces `changed` from inside a row's commit; the same devices in the same mode must not
    // replace the row that is emitting, so only a different device set (or mode) rebuilds the rows (`C17`, `P8`).
    if (!showsDevices(movable)) {
        clearRows();
        buildRows(movable);
    }

    if (document == nullptr) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"— (no current document)")));
        message_->show();
        updateHomeButtons();
        return;
    }
    if (!is_scene) {
        message_->setText(productText(vn::appfw::translate(
          u8"robotstudio", u8"Teaching poses a scene, and a device definition stores no joint values")));
        message_->show();
        updateHomeButtons();
        return;
    }
    if (devices.empty()) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No motion device in this scene")));
        message_->show();
        updateHomeButtons();
        return;
    }
    if (movable.empty()) {
        message_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No movable joint in this scene")));
        message_->show();
        updateHomeButtons();
        return;
    }
    message_->hide();

    if (source.state != nullptr) {
        syncValues(*source.state);
    }
    updateHomeButtons();
}

} // namespace robotstudio

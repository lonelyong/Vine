#include "SceneObjectPosePanel.hpp"

#include <memory>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "PlacementEdit.hpp"
#include "ProductText.hpp"
#include "ReferenceFrames.hpp"
#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

SceneObjectPosePanel::SceneObjectPosePanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QVBoxLayout(impl<QWidget>());
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    subject_ = new QLabel(impl<QWidget>());
    subject_->setWordWrap(true);
    root->addWidget(subject_);

    auto* frame_row = new QHBoxLayout();
    frame_row->addWidget(
      new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"Reference Frame")), impl<QWidget>()));
    reference_        = new QComboBox(impl<QWidget>());
    reference_picker_ = std::make_unique<ReferenceFramePicker>(*reference_);
    frame_row->addWidget(reference_, 1);
    root->addLayout(frame_row);

    placement_         = new PlacementEdit(impl<QWidget>());
    placement_->on_edited = [this]() { commitFields(); };
    root->addWidget(placement_);

    auto* buttons = new QHBoxLayout();
    accept_       = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Ok")), impl<QWidget>());
    reset_        = new QPushButton(productText(vn::appfw::translate(u8"robotstudio", u8"Reset")), impl<QWidget>());
    buttons->addWidget(accept_);
    buttons->addWidget(reset_);
    root->addLayout(buttons);
    root->addStretch(1);

    // A reference pick is a DISPLAY choice: the numbers restate in the new frame and nothing is written (`2.44`).
    QObject::connect(reference_, QOverload<int>::of(&QComboBox::currentIndexChanged), reference_,
                     [this](int) { restateFields(); });
    QObject::connect(accept_, &QPushButton::clicked, accept_, [this]() { acceptPlacement(); });
    QObject::connect(reset_, &QPushButton::clicked, reset_, [this]() { resetPlacement(); });

    setEditable(false);
    rebuild();
}

QString SceneObjectPosePanel::subjectText() const
{
    return subject_->text();
}

int SceneObjectPosePanel::referenceFrameCount() const
{
    return reference_picker_->count();
}

QString SceneObjectPosePanel::referenceFrameText(int index) const
{
    return reference_picker_->label(index);
}

int SceneObjectPosePanel::referenceFrameIndex() const
{
    return reference_picker_->index();
}

void SceneObjectPosePanel::setReferenceFrameIndex(int index)
{
    reference_picker_->setCurrent(index);
}

vn::math::Vec3d SceneObjectPosePanel::placementOffset() const
{
    return placement_->offset();
}

vn::math::Vec3d SceneObjectPosePanel::placementRotation() const
{
    return placement_->rotation();
}

void SceneObjectPosePanel::setPlacement(const vn::math::Vec3d& offset_mm, const vn::math::Vec3d& rotation_deg)
{
    placement_->setOffset(offset_mm.x, offset_mm.y, offset_mm.z);
    placement_->setRotation(rotation_deg.x, rotation_deg.y, rotation_deg.z);
    commitFields();
}

void SceneObjectPosePanel::acceptPlacement()
{
    // Ok accepts what the FIELDS state: an entry that was not yet committed becomes the pose, and then the baseline.
    commitFields();

    RoboticsDocument*                    document = this->document();
    const vn::raw_ptr<vn::robotics::workcell::Workcell> cell = document != nullptr ? document->workcell() : nullptr;
    if (document == nullptr || cell == nullptr || shown_object_ == nullptr) {
        return;
    }
    baseline_ = kit::objectPose(*shown_object_, cell->worldFrame(), document->state());
}

void SceneObjectPosePanel::resetPlacement()
{
    RoboticsDocument* document = this->document();
    if (document == nullptr || shown_object_ == nullptr || baseline_.reference == nullptr) {
        return;
    }
    const kit::EditResult result = document->setObjectPose(shown_object_->name(), baseline_);
    if (!result.ok) {
        report(result.reason);
        restateFields();
    }
}

void SceneObjectPosePanel::rebuild()
{
    RoboticsDocument* document = this->document();
    if (document == nullptr || document->workcell() == nullptr) {
        shown_object_ = nullptr;
        baseline_     = {};
        reference_picker_->setScene(SceneSource{});
    }
    else {
        reference_picker_->setScene(document->sceneSource());
    }
    refreshSubject();
}

void SceneObjectPosePanel::onViewStateChanged()
{
    refreshSubject(); // the selection moved: the subject and the numbers change, the widgets stay (`C17`)
}

void SceneObjectPosePanel::refreshSubject()
{
    RoboticsDocument*                                    document = this->document();
    const vn::raw_ptr<vn::robotics::workcell::Workcell> cell     = document != nullptr ? document->workcell() : nullptr;
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> selected =
      cell != nullptr && view() != nullptr ? view()->selectedObject() : nullptr;

    // The subject decides the sentence AND whether the fields can write; nothing is remembered between refreshes.
    if (document == nullptr) {
        subject_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"— (no current document)")));
        shown_object_ = nullptr;
        setEditable(false);
        return;
    }
    if (cell == nullptr) {
        subject_->setText(productText(vn::appfw::translate(
          u8"robotstudio", u8"A pose belongs to a scene object, and a device definition holds none")));
        shown_object_ = nullptr;
        setEditable(false);
        return;
    }
    if (selected == nullptr) {
        subject_->setText(productText(vn::appfw::translate(u8"robotstudio", u8"No object selected")));
        shown_object_ = nullptr;
        setEditable(false);
        return;
    }

    if (selected != shown_object_) {
        shown_object_ = selected;
        // The baseline is the pose a save writes, so it is captured in the world frame whatever the picker shows.
        baseline_ = kit::objectPose(*selected, cell->worldFrame(), document->state());
    }

    subject_->setText(productText(selected->name()));
    restateFields();
    setEditable(true);
}

void SceneObjectPosePanel::commitFields()
{
    RoboticsDocument* const document = this->document();
    if (document == nullptr || shown_object_ == nullptr) {
        return;
    }

    kit::ObjectPose pose;
    pose.reference    = reference_picker_->current();
    pose.offset_mm    = placement_->offset();
    pose.rotation_deg = placement_->rotation();
    if (pose.reference == nullptr) {
        return;
    }

    const kit::EditResult result = document->setObjectPose(shown_object_->name(), pose);
    if (!result.ok) {
        // The document refused it: put the fields back, so a number on screen is a pose the object has (`2.17`).
        report(result.reason);
        restateFields();
    }
}

void SceneObjectPosePanel::restateFields()
{
    RoboticsDocument* const document = this->document();
    if (document == nullptr || shown_object_ == nullptr) {
        return;
    }
    const vn::robotics::kinematics::Frame* const reference = reference_picker_->current();
    if (reference == nullptr) {
        return;
    }

    const kit::ObjectPose pose = kit::objectPose(*shown_object_, reference, document->state());
    placement_->setOffset(pose.offset_mm.x, pose.offset_mm.y, pose.offset_mm.z);
    placement_->setRotation(pose.rotation_deg.x, pose.rotation_deg.y, pose.rotation_deg.z);
}

void SceneObjectPosePanel::setEditable(bool editable)
{
    editable_ = editable;
    reference_->setEnabled(editable);
    placement_->setEditable(editable);
    accept_->setEnabled(editable);
    reset_->setEnabled(editable);
}

} // namespace robotstudio

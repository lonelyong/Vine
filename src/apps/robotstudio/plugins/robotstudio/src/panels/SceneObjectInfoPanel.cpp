#include "SceneObjectInfoPanel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <robotstudio/kit/Summaries.hpp>

#include "FactRow.hpp"
#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

SceneObjectInfoPanel::SceneObjectInfoPanel(QWidget* parent)
  : PanelBase(new QWidget(parent))
{
    auto* root = new QGridLayout(impl<QWidget>());
    root->setContentsMargins(8, 8, 8, 8);
    root->setHorizontalSpacing(12);
    root->setVerticalSpacing(6);

    for (std::size_t index = 0; index < fields_.size(); ++index) {
        fields_[index] = addFactRow(impl<QWidget>(), *root, static_cast<int>(index), captionOf(static_cast<Field>(index)));
    }
    root->setRowStretch(static_cast<int>(Field::Count), 1);

    rebuild();
}

void SceneObjectInfoPanel::onViewStateChanged()
{
    rebuild(); // only label text and visibility change, so this is safe from inside a slider's signal
}

vn::String SceneObjectInfoPanel::captionOf(Field field)
{
    switch (field) {
        case Field::Type:
            return vn::appfw::translate(u8"robotstudio", u8"Type");
        case Field::Title:
            return vn::appfw::translate(u8"robotstudio", u8"Title");
        case Field::Objects:
            return vn::appfw::translate(u8"robotstudio", u8"Objects");
        case Field::Devices:
            return vn::appfw::translate(u8"robotstudio", u8"Devices");
        case Field::RigidObjects:
            return vn::appfw::translate(u8"robotstudio", u8"Rigid objects");
        case Field::Coordinates:
            return vn::appfw::translate(u8"robotstudio", u8"Coordinates");
        case Field::Frames:
            return vn::appfw::translate(u8"robotstudio", u8"Frames");
        case Field::Name:
            return vn::appfw::translate(u8"robotstudio", u8"Name");
        case Field::Kind:
            return vn::appfw::translate(u8"robotstudio", u8"Kind");
        case Field::Model:
            return vn::appfw::translate(u8"robotstudio", u8"Model");
        case Field::Identity:
            return vn::appfw::translate(u8"robotstudio", u8"Identity");
        case Field::Serial:
            return vn::appfw::translate(u8"robotstudio", u8"Serial number");
        case Field::Manufacturer:
            return vn::appfw::translate(u8"robotstudio", u8"Manufacturer");
        case Field::Version:
            return vn::appfw::translate(u8"robotstudio", u8"Version");
        case Field::Links:
            return vn::appfw::translate(u8"robotstudio", u8"Links");
        case Field::Joints:
            return vn::appfw::translate(u8"robotstudio", u8"Joints");
        case Field::Dof:
            return vn::appfw::translate(u8"robotstudio", u8"Degrees of freedom");
        case Field::Visuals:
            return vn::appfw::translate(u8"robotstudio", u8"Visuals");
        case Field::Collisions:
            return vn::appfw::translate(u8"robotstudio", u8"Collisions");
        case Field::Ranges:
            return vn::appfw::translate(u8"robotstudio", u8"Joint ranges");
        case Field::Count:
        default:
            return {};
    }
}

QString SceneObjectInfoPanel::rangesText(const vn::robotics::kinematics::Q& lower, const vn::robotics::kinematics::Q& upper)
{
    const QLocale locale;
    QStringList   parts;
    const std::size_t count = std::min(lower.size(), upper.size());
    for (std::size_t index = 0; index < count; ++index) {
        parts << QStringLiteral("[%1, %2]").arg(locale.toString(lower[index], 'g', 4), locale.toString(upper[index], 'g', 4));
    }
    return parts.join(QStringLiteral(" · "));
}

void SceneObjectInfoPanel::rebuild()
{
    hideAll();

    RoboticsDocument*      document = this->document();
    const SceneRenderView* view     = this->view();
    if (document == nullptr) {
        setField(Field::Type, productText(vn::appfw::translate(u8"robotstudio", u8"— (no current document)")));
        return;
    }

    const SceneSource source = document->sceneSource();

    // The document block: counted from the one scene the document answers.
    setField(Field::Type, productText(document->typeId()));
    setField(Field::Title, productText(document->title()));
    setField(Field::Objects, source.objects.size());

    std::size_t devices     = 0;
    std::size_t rigid       = 0;
    std::size_t coordinates = 0;
    std::size_t frames      = source.root != nullptr ? 1 : 0; // the root frame is part of the document, not of an object
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        if (object == nullptr) {
            continue;
        }
        // One row per kind: a count that lumps two kinds together states a number no surface can explain (`G1`).
        switch (object->kind()) {
            case vn::robotics::workcell::SceneObjectKind::Device:
                ++devices;
                break;
            case vn::robotics::workcell::SceneObjectKind::RigidObject:
                ++rigid;
                break;
            case vn::robotics::workcell::SceneObjectKind::Coordinate:
                ++coordinates;
                break;
        }
        frames += object->frames().size();
    }
    setField(Field::Devices, devices);
    setField(Field::RigidObjects, rigid);
    setField(Field::Coordinates, coordinates);
    setField(Field::Frames, frames);

    // The selection block: the object the picture selected, never a stale copy of it.
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object = view != nullptr ? view->selectedObject() : nullptr;
    if (object == nullptr) {
        return;
    }
    setField(Field::Name, productText(object->name()));

    // A coordinate has no body to count: its own kind is the whole answer, so no Visuals/Collisions row is invented
    // for it (`G4`).
    if (object->kind() == vn::robotics::workcell::SceneObjectKind::Coordinate) {
        setField(Field::Kind, productText(vn::appfw::translate(u8"robotstudio", u8"Coordinate")));
        return;
    }

    if (const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object)) {
        const kit::DeviceSummary summary = kit::deviceSummary(*device);
        setField(Field::Kind, deviceKindText(summary.kind));
        setField(Field::Model, device->modelName());

        const vn::robotics::workcell::DeviceMetadata& metadata = device->metadata();
        setField(Field::Identity, metadata.id);
        setField(Field::Serial, metadata.sn);
        setField(Field::Manufacturer, metadata.manufacturer);
        setField(Field::Version, metadata.version);

        setField(Field::Links, summary.link_count);
        setField(Field::Joints, summary.joint_count);
        setField(Field::Dof, summary.dof);
        setField(Field::Visuals, summary.visual_count);
        setField(Field::Collisions, summary.collision_count);

        if (const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(device)) {
            const QString ranges = rangesText(motion->lowerBounds(), motion->upperBounds());
            if (!ranges.isEmpty()) {
                setField(Field::Ranges, ranges);
            }
        }
        return;
    }

    if (const auto* part = dynamic_cast<const vn::robotics::workcell::RigidObject*>(object)) {
        setField(Field::Kind, productText(vn::appfw::translate(u8"robotstudio", u8"Rigid object")));
        setField(Field::Visuals, part->visuals().size());
        setField(Field::Collisions, part->collisions().size());
    }
}

} // namespace robotstudio

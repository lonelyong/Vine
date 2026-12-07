#pragma once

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

#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.properties`: the document's facts and the selected object's, read-only (3.7).
 *
 * @details
 * - TWO BLOCKS, ONE SOURCE PER QUESTION: the document block (type, title, object/device/rigid/frame counts) is counted
 *   from the document's `SceneSource`; the selection block is `kit::deviceSummary` for a device and the rigid body's
 *   own vectors for a part. No fact is remembered by the panel, so an edit shows up on the next refresh (`G1`).
 * - READ-ONLY IN THIS ROUND: nothing here writes; posing is the teaching panel's and editing is the backlog (`RS1`).
 * - THE ROWS ARE FIXED AND ONLY THEIR TEXT CHANGES: a row that carries no fact is hidden, never deleted. That is what
 *   lets this panel answer a scene's joint write, which is announced from inside the teaching panel's slider signal
 *   (a scene's pose is content, 2.7), without tearing down a widget from inside another widget's handler (`PanelBase`).
 * - A device's own facts (kind, model, metadata, counts, joint ranges) are the same numbers any other surface would
 *   need, so the panel asks `robotstudio::kit` for them instead of walking links again (`G1`).
 */
class SceneObjectInfoPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit SceneObjectInfoPanel(QWidget* parent = nullptr)
      : PanelBase(new QWidget(parent))
    {
        auto* root   = new QGridLayout(impl<QWidget>());
        root->setContentsMargins(8, 8, 8, 8);
        root->setHorizontalSpacing(12);
        root->setVerticalSpacing(6);

        for (std::size_t index = 0; index < fields_.size(); ++index) {
            FieldLabels& field = fields_[index];
            field.caption      = new QLabel(productText(captionOf(static_cast<Field>(index))), impl<QWidget>());
            field.value        = new QLabel(impl<QWidget>());
            field.value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            root->addWidget(field.caption, static_cast<int>(index), 0, Qt::AlignRight | Qt::AlignTop);
            root->addWidget(field.value, static_cast<int>(index), 1);
        }
        root->setRowStretch(static_cast<int>(Field::Count), 1);

        rebuild();
    }

  public:
    /**
     * @brief The value shown beside one caption.
     *
     * @param caption The English source caption (`"Name"`, `"Visuals"`, ...).
     * @return The value's text; empty when the row is hidden or the caption is unknown.
     */
    QString valueText(const char* caption) const
    {
        const FieldLabels* field = find(caption);
        return field != nullptr ? field->value->text() : QString();
    }

    /**
     * @brief Whether one row carries a fact right now.
     *
     * @param caption The English source caption.
     * @return true when the row is shown.
     */
    bool fieldVisible(const char* caption) const
    {
        const FieldLabels* field = find(caption);
        return field != nullptr && !field->value->isHidden();
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override
    {
        rebuild(); // only label text and visibility change, so this is safe from inside a slider's signal
    }

  private:
    /// Every row this panel can show; the order is the order they are laid out in.
    enum class Field : std::size_t
    {
        Type,
        Title,
        Objects,
        Devices,
        RigidObjects,
        Frames,
        Name,
        Kind,
        Model,
        Identity,
        Serial,
        Manufacturer,
        Version,
        Links,
        Joints,
        Dof,
        Visuals,
        Collisions,
        Ranges,
        Count,
    };

    /// One caption and its value.
    struct FieldLabels {
        QLabel* caption{ nullptr };
        QLabel* value{ nullptr };
    };

    /**
     * @brief The translated caption of one row.
     *
     * @param field The row.
     * @return Its caption.
     */
    static vn::String captionOf(Field field)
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

    /// Hides every row: the next write shows the ones that carry a fact.
    void hideAll()
    {
        for (FieldLabels& field : fields_) {
            field.value->clear();
            field.caption->hide();
            field.value->hide();
        }
    }

    /// Shows one row with its value.
    void setField(Field field, const QString& text)
    {
        FieldLabels& target = fields_[static_cast<std::size_t>(field)];
        target.value->setText(text);
        target.caption->show();
        target.value->show();
    }

    void setField(Field field, const vn::String& text)
    {
        if (!text.empty()) {
            setField(field, productText(text));
        }
    }

    void setField(Field field, std::size_t count)
    {
        setField(field, QString::number(static_cast<qulonglong>(count)));
    }

    /// The row behind a caption, or null.
    [[nodiscard]] const FieldLabels* find(const char* caption) const
    {
        // The caller passes the English source; the caption on screen is its translation, so the lookup translates too
        // (the same way captionOf() did when the row was built), and an accessor keeps working in every language.
        const QString wanted = productText(vn::appfw::translate("robotstudio", caption));
        for (const FieldLabels& field : fields_) {
            if (field.caption->text() == wanted) {
                return &field;
            }
        }
        return nullptr;
    }

    /**
     * @brief The kind of one device, as the UI names it.
     *
     * @param kind The device kind the model states.
     * @return The translated label.
     */
    static QString deviceKindText(vn::robotics::workcell::DeviceKind kind)
    {
        switch (kind) {
            case vn::robotics::workcell::DeviceKind::Manipulator:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Manipulator"));
            case vn::robotics::workcell::DeviceKind::ExternalAxis:
                return productText(vn::appfw::translate(u8"robotstudio", u8"External axis"));
            case vn::robotics::workcell::DeviceKind::Positioner:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Positioner"));
            case vn::robotics::workcell::DeviceKind::Scanner:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Scanner"));
            case vn::robotics::workcell::DeviceKind::Tool:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Tool"));
            case vn::robotics::workcell::DeviceKind::Other:
            default:
                return productText(vn::appfw::translate(u8"robotstudio", u8"Other"));
        }
    }

    /**
     * @brief One device's joint ranges as `[lo, hi]` pairs.
     *
     * @param lower The lower bounds.
     * @param upper The upper bounds.
     * @return The text, one pair per degree of freedom.
     */
    static QString rangesText(const vn::robotics::kinematics::Q& lower, const vn::robotics::kinematics::Q& upper)
    {
        const QLocale locale;
        QStringList   parts;
        const std::size_t count = std::min(lower.size(), upper.size());
        for (std::size_t index = 0; index < count; ++index) {
            parts << QStringLiteral("[%1, %2]").arg(locale.toString(lower[index], 'g', 4), locale.toString(upper[index], 'g', 4));
        }
        return parts.join(QStringLiteral(" · "));
    }

  private:
    std::array<FieldLabels, static_cast<std::size_t>(Field::Count)> fields_{};
};

inline void SceneObjectInfoPanel::rebuild()
{
    hideAll();

    RoboticsDocument*         document = this->document();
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

    std::size_t devices = 0;
    std::size_t rigid   = 0;
    std::size_t frames  = source.root != nullptr ? 1 : 0; // the root frame is part of the document, not of an object
    for (const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object : source.objects) {
        if (object == nullptr) {
            continue;
        }
        if (object->kind() == vn::robotics::workcell::SceneObjectKind::Device) {
            ++devices;
        }
        else {
            ++rigid;
        }
        frames += object->frames().size();
    }
    setField(Field::Devices, devices);
    setField(Field::RigidObjects, rigid);
    setField(Field::Frames, frames);

    // The selection block: the object the picture selected, never a stale copy of it.
    const vn::raw_ptr<const vn::robotics::workcell::SceneObject> object = view != nullptr ? view->selectedObject() : nullptr;
    if (object == nullptr) {
        return;
    }
    setField(Field::Name, productText(object->name()));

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
        setField(Field::Visuals, part->body().visuals().size());
        setField(Field::Collisions, part->body().collisions().size());
    }
}

} // namespace robotstudio

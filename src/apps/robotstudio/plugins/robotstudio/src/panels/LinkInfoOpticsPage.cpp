#include "LinkInfoOpticsPage.hpp"

#include <optional>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/Translation.hpp>
#include <robotstudio/kit/Chain.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/// The pixel counts a pinhole device states.
constexpr int kPixelMaximum = 1000000;
/// The intrinsic numbers (focal lengths and principal point), in pixels.
constexpr double kIntrinsicMaximum = 10000000.0;
/// The clip planes, in the model's length unit.
constexpr double kPlaneMaximum = 10000000.0;
/// The decimals every number field states: millimetres and pixels, three places.
constexpr int kNumberDecimals = 3;

/**
 * @brief Builds one double field with the page's range and precision.
 *
 * @param parent  The owning widget.
 * @param minimum The lowest value it accepts.
 * @param maximum The highest value it accepts.
 * @return The field.
 */
QDoubleSpinBox* makeNumber(QWidget* parent, double minimum, double maximum)
{
    auto* box = new QDoubleSpinBox(parent);
    box->setDecimals(kNumberDecimals);
    box->setRange(minimum, maximum);
    box->setKeyboardTracking(false);
    return box;
}

} // namespace

bool LinkInfoOpticsPage::Stated::operator==(const Stated& other) const
{
    if (device != other.device || !(link_name == other.link_name) || role != other.role || has_spec != other.has_spec) {
        return false;
    }
    if (!has_spec) {
        return true;
    }
    // Both sides are copies of the same definition values, so an unchanged page compares equal exactly.
    return spec.width == other.spec.width && spec.height == other.spec.height &&
           spec.near_plane == other.spec.near_plane && spec.far_plane == other.spec.far_plane &&
           spec.design_intrinsics.focal_x == other.spec.design_intrinsics.focal_x &&
           spec.design_intrinsics.focal_y == other.spec.design_intrinsics.focal_y &&
           spec.design_intrinsics.center_x == other.spec.design_intrinsics.center_x &&
           spec.design_intrinsics.center_y == other.spec.design_intrinsics.center_y;
}

LinkInfoOpticsPage::LinkInfoOpticsPage(QWidget* parent)
  : widget_(new QWidget(parent))
{
    build();
}

void LinkInfoOpticsPage::build()
{
    auto* layout = new QVBoxLayout(widget_);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto* role_form = new QFormLayout();
    role_form->setHorizontalSpacing(12);
    role_ = new QComboBox(widget_);
    role_form->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Role")), role_);
    layout->addLayout(role_form);

    // The words are ONE vocabulary with the link list's kind cell (`linkRoleText`), so a role cannot read differently
    // on the two surfaces that state it.
    const kit::LinkRole roles[] = { kit::LinkRole::None, kit::LinkRole::Camera, kit::LinkRole::Projector };
    for (const kit::LinkRole role : roles) {
        role_->addItem(linkRoleText(role), static_cast<int>(role));
    }
    QObject::connect(role_, &QComboBox::activated, role_, [this](int) {
        if (on_role_changed) {
            on_role_changed(role());
        }
    });

    role_hint_ = new QLabel(
      productText(vn::appfw::translate(u8"robotstudio", u8"The base link carries no joint, so it cannot take a role.")),
      widget_);
    role_hint_->setWordWrap(true);
    layout->addWidget(role_hint_);

    pinhole_group_ = new QGroupBox(productText(vn::appfw::translate(u8"robotstudio", u8"Pinhole")), widget_);
    auto* numbers  = new QFormLayout(pinhole_group_);
    numbers->setHorizontalSpacing(12);
    numbers->setVerticalSpacing(6);

    // The resolution is a whole number of pixels; everything else is a real-valued pixel count or a length.
    pixels_[0] = new QSpinBox(pinhole_group_);
    pixels_[0]->setRange(0, kPixelMaximum);
    pixels_[0]->setKeyboardTracking(false);
    pixels_[1] = new QSpinBox(pinhole_group_);
    pixels_[1]->setRange(0, kPixelMaximum);
    pixels_[1]->setKeyboardTracking(false);
    numbers->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Width")), pixels_[0]);
    numbers->addRow(productText(vn::appfw::translate(u8"robotstudio", u8"Height")), pixels_[1]);

    const vn::String captions[6] = {
        vn::appfw::translate(u8"robotstudio", u8"Focal X"),
        vn::appfw::translate(u8"robotstudio", u8"Focal Y"),
        vn::appfw::translate(u8"robotstudio", u8"Center X"),
        vn::appfw::translate(u8"robotstudio", u8"Center Y"),
        vn::appfw::translate(u8"robotstudio", u8"Near plane"),
        vn::appfw::translate(u8"robotstudio", u8"Far plane"),
    };
    for (std::size_t index = 0; index < numbers_.size(); ++index) {
        // The principal point may sit outside the image after a calibration; the focal lengths and planes may not be
        // negative.
        const bool signed_number = index == 2 || index == 3;
        numbers_[index] = makeNumber(pinhole_group_, signed_number ? -kIntrinsicMaximum : 0.0,
                                     index < 4 ? kIntrinsicMaximum : kPlaneMaximum);
        numbers->addRow(productText(captions[index]), numbers_[index]);
    }

    for (QSpinBox* const box : pixels_) {
        QObject::connect(box, &QSpinBox::editingFinished, box, [this]() { commitNumbers(); });
    }
    for (QDoubleSpinBox* const box : numbers_) {
        QObject::connect(box, &QDoubleSpinBox::editingFinished, box, [this]() { commitNumbers(); });
    }
    layout->addWidget(pinhole_group_);

    empty_ = new QLabel(productText(vn::appfw::translate(u8"robotstudio", u8"This link carries no camera or projector.")),
                        widget_);
    empty_->setWordWrap(true);
    layout->addWidget(empty_);
    layout->addStretch(1);
}

void LinkInfoOpticsPage::state(const vn::robotics::workcell::Device& device,
                               const vn::robotics::workcell::Link& link, bool editable)
{
    // ONE READ FOR BOTH FACTS: the role and the numbers come from the same part, so the page asks once instead of
    // resolving the link, its carrier and its part again per question (`2.46`).
    const kit::LinkOptics optics = kit::linkOptics(device, link.name());
    const bool            base   = kit::carrierJoint(device, link) == nullptr;

    Stated stated;
    stated.device    = &device;
    stated.link_name = link.name();
    stated.role      = optics.role;
    stated.has_spec  = optics.pinhole.has_value();
    if (optics.pinhole.has_value()) {
        stated.spec = *optics.pinhole;
    }

    role_->setEnabled(editable && !base);
    const bool restate = !(stated == stated_);
    stated_            = stated;

    // WHAT THE PAGE OFFERS IS DERIVED ON EVERY CALL: an editability change must reach the controls even when the stored
    // numbers did not move, or a document that stopped owning the definition would leave a field that still dispatches
    // an edit (`G11`). Only the VALUES below are protected by the comparison (`P16`).
    const bool has_role = stated.role != kit::LinkRole::None;
    role_hint_->setVisible(base);
    empty_->setVisible(!has_role);
    pinhole_group_->setVisible(has_role);
    pinhole_group_->setEnabled(editable);
    numbers_enabled_ = editable && has_role;

    if (!restate) {
        return;
    }

    updating_ = true;
    {
        const QSignalBlocker blocker(role_);
        // The item data IS the role: a state that reads one list cannot drift from the one that adds the entries.
        const int index = role_->findData(static_cast<int>(stated.role));
        role_->setCurrentIndex(index >= 0 ? index : 0);
    }

    const kit::PinholeSpec numbers = optics.pinhole.value_or(kit::PinholeSpec{});
    setValue(Number::Width, numbers.width);
    setValue(Number::Height, numbers.height);
    setValue(Number::FocalX, numbers.design_intrinsics.focal_x);
    setValue(Number::FocalY, numbers.design_intrinsics.focal_y);
    setValue(Number::CenterX, numbers.design_intrinsics.center_x);
    setValue(Number::CenterY, numbers.design_intrinsics.center_y);
    setValue(Number::NearPlane, numbers.near_plane);
    setValue(Number::FarPlane, numbers.far_plane);
    updating_ = false;
}

void LinkInfoOpticsPage::clear()
{
    stated_          = {};
    numbers_enabled_ = false;
    updating_        = true;
    {
        const QSignalBlocker blocker(role_);
        role_->setCurrentIndex(0);
    }
    role_->setEnabled(false);
    role_hint_->hide();
    empty_->hide();
    pinhole_group_->hide();
    updating_ = false;
}

kit::PinholeSpec LinkInfoOpticsPage::spec() const
{
    return kit::PinholeSpec{
        .width             = static_cast<int>(value(Number::Width)),
        .height            = static_cast<int>(value(Number::Height)),
        .near_plane        = value(Number::NearPlane),
        .far_plane         = value(Number::FarPlane),
        .design_intrinsics = vn::robotics::workcell::Scanner::PinholeIntrinsics{
            .focal_x  = value(Number::FocalX),
            .focal_y  = value(Number::FocalY),
            .center_x = value(Number::CenterX),
            .center_y = value(Number::CenterY),
        },
    };
}

kit::LinkRole LinkInfoOpticsPage::role() const
{
    return static_cast<kit::LinkRole>(role_->currentData().toInt());
}

int LinkInfoOpticsPage::roleCount() const
{
    return role_->count();
}

int LinkInfoOpticsPage::roleIndex() const
{
    return role_->currentIndex();
}

void LinkInfoOpticsPage::selectRole(int index)
{
    if (index < 0 || index >= role_->count()) {
        return;
    }
    role_->setCurrentIndex(index);
    if (on_role_changed) {
        on_role_changed(role());
    }
}

bool LinkInfoOpticsPage::numbersEnabled() const
{
    return numbers_enabled_;
}

double LinkInfoOpticsPage::number(int index) const
{
    return index >= 0 ? value(static_cast<Number>(index)) : 0.0;
}

void LinkInfoOpticsPage::putNumber(int index, double stated)
{
    if (index < 0) {
        return;
    }
    const Number number = static_cast<Number>(index);
    if (number == Number::Count) {
        return;
    }
    setValue(number, stated);
    commitNumbers();
}

double LinkInfoOpticsPage::value(Number number) const
{
    switch (number) {
        case Number::Width:
            return pixels_[0]->value();
        case Number::Height:
            return pixels_[1]->value();
        case Number::FocalX:
            return numbers_[0]->value();
        case Number::FocalY:
            return numbers_[1]->value();
        case Number::CenterX:
            return numbers_[2]->value();
        case Number::CenterY:
            return numbers_[3]->value();
        case Number::NearPlane:
            return numbers_[4]->value();
        case Number::FarPlane:
            return numbers_[5]->value();
        case Number::Count:
        default:
            return 0.0;
    }
}

void LinkInfoOpticsPage::setValue(Number number, double stated)
{
    switch (number) {
        case Number::Width:
            pixels_[0]->setValue(static_cast<int>(stated));
            break;
        case Number::Height:
            pixels_[1]->setValue(static_cast<int>(stated));
            break;
        case Number::FocalX:
            numbers_[0]->setValue(stated);
            break;
        case Number::FocalY:
            numbers_[1]->setValue(stated);
            break;
        case Number::CenterX:
            numbers_[2]->setValue(stated);
            break;
        case Number::CenterY:
            numbers_[3]->setValue(stated);
            break;
        case Number::NearPlane:
            numbers_[4]->setValue(stated);
            break;
        case Number::FarPlane:
            numbers_[5]->setValue(stated);
            break;
        case Number::Count:
        default:
            break;
    }
}

void LinkInfoOpticsPage::commitNumbers()
{
    if (updating_ || !numbers_enabled_) {
        return;
    }
    if (on_edited) {
        on_edited();
    }
}

} // namespace robotstudio

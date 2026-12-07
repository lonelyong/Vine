#pragma once

#include <cstddef>
#include <string_view>

#include <QByteArray>
#include <QString>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Device.hpp>

namespace robotstudio
{

/**
 * @brief Gives Qt one of this product's strings.
 *
 * @details
 * - `vn::String` is UTF-8 and Qt takes the bytes, so this is the whole conversion a panel needs.
 * - The translation itself is written at the call site as `vn::appfw::translate(u8"robotstudio", u8"...")`: that call
 *   with two literals is what `lupdate` extracts, so a wrapper around it would keep the catalogue from being built.
 *
 * @param text The string to show.
 * @return The same text as a `QString`.
 */
inline QString productText(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief The command-argument spelling of a Qt string.
 *
 * @details
 * - A form holds what the user typed as a `QString` and a command takes a `vn::String`; this is the ONE conversion
 *   between them, so two forms cannot encode the same text differently (`G6`).
 *
 * @param text The text a field holds.
 * @return The same text, as the UTF-8 string a command argument carries.
 */
inline vn::String commandText(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return vn::String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief The kind column of one joint: its motion type, not its name.
 *
 * @details
 * - One spelling for every surface that names a joint kind (the structure tree, the link info panel): two copies of
 *   this mapping would answer the same question differently the moment a frame type is added (`G1`).
 *
 * @param joint The joint to name.
 * @return The translated joint type.
 */
inline QString jointKindText(const vn::robotics::kinematics::Frame& joint)
{
    switch (joint.frameType()) {
        case vn::robotics::kinematics::FrameType::RevoluteJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · revolute"));
        case vn::robotics::kinematics::FrameType::PrismaticJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · prismatic"));
        case vn::robotics::kinematics::FrameType::PlanarJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · planar"));
        case vn::robotics::kinematics::FrameType::Fixed:
        default:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Joint · fixed"));
    }
}

/**
 * @brief The kind of one device, as the product names it.
 *
 * @details
 * - ONE SPELLING PER KIND: the Backstage New page's entries and the properties panel's `Kind` row read this switch,
 *   so a kind cannot be "External axis" on one surface and "External Axis" on the other (`G1`, `G6`). The kit
 *   carries no UI text (it links neither Appfw nor Qt), so the words live on this side.
 * - It is the WORD for a kind, not a list of what can be built: which kinds a New entry offers is `kit::deviceKinds()`,
 *   and a kind that list does not carry gets no entry regardless of the label here (`2.23`).
 *
 * @param kind The device kind the model states.
 * @return The translated label; "Other" for a kind this product has no word for.
 */
inline QString deviceKindText(vn::robotics::workcell::DeviceKind kind)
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

} // namespace robotstudio

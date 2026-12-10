#include "ProductText.hpp"

#include <cstddef>
#include <string_view>

#include <QByteArray>
#include <QString>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>

namespace robotstudio
{

QString productText(const vn::String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

vn::String commandText(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return vn::String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

QString jointKindText(vn::robotics::kinematics::FrameType type)
{
    switch (type) {
        case vn::robotics::kinematics::FrameType::RevoluteJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Revolute"));
        case vn::robotics::kinematics::FrameType::PrismaticJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Prismatic"));
        case vn::robotics::kinematics::FrameType::PlanarJoint:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Planar"));
        case vn::robotics::kinematics::FrameType::Fixed:
        default:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Fixed"));
    }
}

QString jointKindText(const vn::robotics::kinematics::Frame& joint)
{
    return jointKindText(joint.frameType());
}

QString deviceKindText(vn::robotics::workcell::DeviceKind kind)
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

QString linkRoleText(robotstudio::kit::LinkRole role)
{
    switch (role) {
        case robotstudio::kit::LinkRole::Camera:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Camera"));
        case robotstudio::kit::LinkRole::Projector:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Projector"));
        case robotstudio::kit::LinkRole::None:
        default:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Link"));
    }
}

QString ikSolverText(vn::robotics::kinematics::IKSolverType type)
{
    switch (type) {
        case vn::robotics::kinematics::IKSolverType::Pieper:
            return QStringLiteral("Pieper");
        case vn::robotics::kinematics::IKSolverType::Iterative:
            return productText(vn::appfw::translate(u8"robotstudio", u8"Iterative"));
        case vn::robotics::kinematics::IKSolverType::None:
        default:
            return productText(vn::appfw::translate(u8"robotstudio", u8"None"));
    }
}

} // namespace robotstudio

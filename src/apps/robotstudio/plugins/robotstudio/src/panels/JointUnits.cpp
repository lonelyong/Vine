#include "JointUnits.hpp"

#include <QLocale>
#include <QString>

namespace robotstudio
{

QString UnitSpec::text(double model) const
{
    const QLocale locale;
    return locale.toString(toDisplay(model), 'f', decimals) + suffix;
}

UnitSpec jointUnits(vn::robotics::kinematics::DofType type)
{
    if (type == vn::robotics::kinematics::DofType::PrismaticJoint) {
        return UnitSpec{ .scale = 1.0, .suffix = QStringLiteral(" mm"), .decimals = 3 };
    }
    return UnitSpec{ .scale = 180.0 / 3.14159265358979323846, .suffix = QStringLiteral(" °"), .decimals = 3 };
}

} // namespace robotstudio

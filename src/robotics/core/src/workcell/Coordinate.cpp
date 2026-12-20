#include <vine/robotics/workcell/Coordinate.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

Coordinate::Coordinate(const String& name)
  : SceneObject(name)
{}

Coordinate::~Coordinate() = default;

SceneObjectKind Coordinate::kind() const
{
    return SceneObjectKind::Coordinate;
}

VN_ROBOTICS_WORKCELL_NS_END

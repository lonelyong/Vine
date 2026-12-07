#include <vine/robotics/workcell/Link.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

VN_OBJECT_META_IMPL(Link, FramedObject, vn::INameable)

Link::Link(const String& name)
  : FramedObject(name)
{}

Link::~Link() = default;

void Link::copyFrom(const Link& other)
{
    // The shared base keeps the name; the body geometry copies with the definition, and the frame and the owning
    // device are rebound by the caller that builds the new frame tree.
    setName(other.name());
    visuals_    = other.visuals_;
    collisions_ = other.collisions_;
    setBaseFrame(nullptr);
    device_     = nullptr;
}

VN_ROBOTICS_WORKCELL_NS_END

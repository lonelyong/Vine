#include <vine/brep/Body.hpp>

#include <exception>
#include <optional>
#include <utility>

#include "TopologyBuild.hpp"

VN_BREP_NS_BEGIN

Body::Body(BodyId id, vn::String name, vn::sptr<const vn::models::BrepShape> shape, Topology topology)
  : id_(id)
  , name_(std::move(name))
  , shape_(std::move(shape))
  , topology_(std::move(topology))
{}

BodyId Body::id() const noexcept
{
    return id_;
}

const vn::String& Body::name() const noexcept
{
    return name_;
}

vn::rptr<const vn::models::BrepShape> Body::shape() const noexcept
{
    return shape_.get();
}

const Topology& Body::topology() const noexcept
{
    return topology_;
}

vn::sptr<const Body> makeBody(BodyId id, vn::sptr<const vn::models::BrepShape> shape)
{
    if (!id.isValid()) {
        return {};
    }
#if defined(VN_BREP_HAS_OCCT)
    if (shape == nullptr || !shape->isValid() || shape->shape() == nullptr || shape->shape()->IsNull()) {
        return {};
    }

    try {
        std::optional<Topology> topology = detail::buildFreshTopology(*shape->shape());
        if (!topology.has_value()) {
            return {};
        }
        return vn::make_shared<Body>(id, shape->name(), std::move(shape), std::move(*topology));
    }
    catch (const std::exception&) {
        return {};
    }
#else
    (void)shape;
    return {};
#endif
}

VN_BREP_NS_END

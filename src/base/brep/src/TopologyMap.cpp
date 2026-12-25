#include <vine/brep/TopologyMap.hpp>

#include <utility>

VN_BREP_NS_BEGIN

TopologyMap::TopologyMap() = default;

TopologyMap::TopologyMap(std::vector<ElementRecord> faces, std::vector<ElementRecord> edges)
  : faces_(std::move(faces))
  , edges_(std::move(edges))
{}

const std::vector<ElementRecord>& TopologyMap::faces() const noexcept
{
    return faces_;
}

const std::vector<ElementRecord>& TopologyMap::edges() const noexcept
{
    return edges_;
}

std::size_t TopologyMap::faceCount() const noexcept
{
    return faces_.size();
}

std::size_t TopologyMap::edgeCount() const noexcept
{
    return edges_.size();
}

const ElementRecord& TopologyMap::face(std::uint32_t ordinal) const noexcept
{
    return faces_[ordinal];
}

const ElementRecord& TopologyMap::edge(std::uint32_t ordinal) const noexcept
{
    return edges_[ordinal];
}

VN_BREP_NS_END

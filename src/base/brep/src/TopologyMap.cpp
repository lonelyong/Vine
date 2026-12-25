#include <vine/brep/TopologyMap.hpp>

#include <cstddef>
#include <span>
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

bool TopologyMap::matchesModel(const vn::models::Model& model) const
{
    const std::span<const vn::models::Model::Entry> entries = model.meshes();
    const auto                                      fits    = [&](const std::vector<ElementRecord>& records, bool faces) {
        for (const ElementRecord& record : records) {
            if (!record.span.has_value()) {
                continue;
            }
            const ElementSpan& span = *record.span;
            if (span.count == 0u || span.entry >= entries.size()) {
                return false;
            }
            const vn::models::Mesh* const mesh = entries[span.entry].mesh.get();
            if (mesh == nullptr) {
                return false;
            }
            const std::size_t available = faces ? mesh->triangleCount() : mesh->segmentCount();
            if (span.first_ordinal > available || static_cast<std::size_t>(span.count) > available - span.first_ordinal) {
                return false;
            }
        }
        return true;
    };
    return fits(faces_, true) && fits(edges_, false);
}

VN_BREP_NS_END

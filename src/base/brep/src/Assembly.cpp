#include <vine/brep/Assembly.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

VN_BREP_NS_BEGIN

OccurrencePath::OccurrencePath(std::vector<OccurrenceId> ids)
  : ids_(std::move(ids))
{}

bool OccurrencePath::empty() const noexcept
{
    return ids_.empty();
}

std::size_t OccurrencePath::depth() const noexcept
{
    return ids_.size();
}

std::span<const OccurrenceId> OccurrencePath::ids() const noexcept
{
    return ids_;
}

OccurrencePath OccurrencePath::appended(OccurrenceId id) const
{
    OccurrencePath result = *this;
    result.ids_.push_back(id);
    return result;
}

std::size_t OccurrencePathHash::operator()(const OccurrencePath& path) const noexcept
{
    std::size_t hash = 0xcbf29ce484222325ULL;
    for (const OccurrenceId id : path.ids()) {
        hash ^= static_cast<std::size_t>(id.value()) + 0x9e3779b97f4a7c15ULL + (hash << 6u) + (hash >> 2u);
    }
    return hash;
}

AssemblyDefinition::AssemblyDefinition(AssemblyId id, vn::String name, std::vector<Occurrence> occurrences)
  : id_(id)
  , name_(std::move(name))
  , occurrences_(std::move(occurrences))
{}

AssemblyId AssemblyDefinition::id() const noexcept
{
    return id_;
}

const vn::String& AssemblyDefinition::name() const noexcept
{
    return name_;
}

std::span<const Occurrence> AssemblyDefinition::occurrences() const noexcept
{
    return occurrences_;
}

vn::rptr<const Occurrence> AssemblyDefinition::occurrence(OccurrenceId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::find_if(occurrences_.begin(), occurrences_.end(),
                                    [id](const Occurrence& occurrence) { return occurrence.id == id; });
    return found != occurrences_.end() ? &*found : nullptr;
}

Assembly::Assembly() = default;

Assembly::Assembly(AssemblyId root, std::vector<vn::sptr<const AssemblyDefinition>> definitions,
                   std::vector<vn::sptr<const Part>> parts)
  : root_(root)
  , definitions_(std::move(definitions))
  , parts_(std::move(parts))
{
    const auto by_definition_id = [](const vn::sptr<const AssemblyDefinition>& left,
                                     const vn::sptr<const AssemblyDefinition>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    };
    const auto by_part_id = [](const vn::sptr<const Part>& left, const vn::sptr<const Part>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    };
    std::sort(definitions_.begin(), definitions_.end(), by_definition_id);
    std::sort(parts_.begin(), parts_.end(), by_part_id);
}

AssemblyId Assembly::root() const noexcept
{
    return root_;
}

std::span<const vn::sptr<const AssemblyDefinition>> Assembly::definitions() const noexcept
{
    return definitions_;
}

std::span<const vn::sptr<const Part>> Assembly::parts() const noexcept
{
    return parts_;
}

vn::rptr<const AssemblyDefinition> Assembly::definition(AssemblyId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(definitions_.begin(), definitions_.end(), id,
                                        [](const vn::sptr<const AssemblyDefinition>& definition, AssemblyId wanted) {
                                            return definition != nullptr && definition->id() < wanted;
                                        });
    if (found == definitions_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

vn::rptr<const Part> Assembly::part(PartId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(parts_.begin(), parts_.end(), id,
                                        [](const vn::sptr<const Part>& part, PartId wanted) {
                                            return part != nullptr && part->id() < wanted;
                                        });
    if (found == parts_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

std::optional<std::uint32_t> Assembly::definitionIndex(AssemblyId id) const noexcept
{
    if (!id.isValid()) {
        return std::nullopt;
    }
    const auto found = std::lower_bound(definitions_.begin(), definitions_.end(), id,
                                        [](const vn::sptr<const AssemblyDefinition>& definition, AssemblyId wanted) {
                                            return definition != nullptr && definition->id() < wanted;
                                        });
    if (found == definitions_.end() || *found == nullptr || (*found)->id() != id) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - definitions_.begin());
}

std::optional<std::uint32_t> Assembly::partIndex(PartId id) const noexcept
{
    if (!id.isValid()) {
        return std::nullopt;
    }
    const auto found = std::lower_bound(parts_.begin(), parts_.end(), id,
                                        [](const vn::sptr<const Part>& part, PartId wanted) {
                                            return part != nullptr && part->id() < wanted;
                                        });
    if (found == parts_.end() || *found == nullptr || (*found)->id() != id) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - parts_.begin());
}

VN_BREP_NS_END

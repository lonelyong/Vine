#include <vine/brep/Part.hpp>

#include <algorithm>
#include <utility>

VN_BREP_NS_BEGIN

Part::Part(PartId id, vn::String name, std::vector<vn::sptr<const Body>> bodies)
  : id_(id)
  , name_(std::move(name))
  , bodies_(std::move(bodies))
{
    std::sort(bodies_.begin(), bodies_.end(), [](const vn::sptr<const Body>& left, const vn::sptr<const Body>& right) {
        if (left == nullptr || right == nullptr) {
            return left != nullptr;
        }
        return left->id() < right->id();
    });
}

PartId Part::id() const noexcept
{
    return id_;
}

const vn::String& Part::name() const noexcept
{
    return name_;
}

std::span<const vn::sptr<const Body>> Part::bodies() const noexcept
{
    return bodies_;
}

vn::rptr<const Body> Part::body(BodyId id) const noexcept
{
    if (!id.isValid()) {
        return nullptr;
    }
    const auto found = std::lower_bound(bodies_.begin(), bodies_.end(), id,
                                        [](const vn::sptr<const Body>& body, BodyId wanted) {
                                            return body != nullptr && body->id() < wanted;
                                        });
    if (found == bodies_.end() || *found == nullptr || (*found)->id() != id) {
        return nullptr;
    }
    return found->get();
}

VN_BREP_NS_END

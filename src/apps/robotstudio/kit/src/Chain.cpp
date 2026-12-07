#include <robotstudio/kit/Chain.hpp>

#include <cstddef>
#include <unordered_map>
#include <utility>

namespace robotstudio::kit
{

std::vector<ChainLink> deviceChain(const vn::robotics::workcell::Device& device)
{
    const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device.links();
    if (links.empty() || links.front() == nullptr) {
        return {};
    }

    // One index for the whole walk: every joint names two links, and the chain is read by position, not by scanning.
    std::unordered_map<const vn::robotics::workcell::Link*, std::size_t> index_of;
    index_of.reserve(links.size());
    for (std::size_t index = 0; index < links.size(); ++index) {
        if (links[index] != nullptr) {
            index_of.emplace(links[index], index);
        }
    }

    std::vector<std::vector<std::size_t>>             children(links.size());
    std::vector<const vn::robotics::workcell::Joint*> carriers(links.size(), nullptr);
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device.joints()) {
        if (joint == nullptr || joint->childLink() == nullptr) {
            continue;
        }
        const auto child = index_of.find(joint->childLink());
        if (child == index_of.end()) {
            continue;
        }
        carriers[child->second] = joint;
        const auto parent = index_of.find(joint->parentLink());
        if (parent != index_of.end()) {
            children[parent->second].push_back(child->second);
        }
    }

    // Depth-first from the base link, so a link's subtree is contiguous: that is the order a tree renders.
    std::vector<ChainLink> chain;
    std::vector<std::pair<std::size_t, std::optional<std::uint32_t>>> pending;
    std::vector<bool> visited(links.size(), false);
    chain.reserve(links.size());
    pending.emplace_back(0u, std::nullopt);
    while (!pending.empty()) {
        const std::pair<std::size_t, std::optional<std::uint32_t>> next = pending.back();
        pending.pop_back();
        if (visited[next.first]) {
            continue;
        }
        visited[next.first] = true;
        chain.push_back(ChainLink{ .link_index   = static_cast<std::uint32_t>(next.first),
                                   .parent_index = next.second,
                                   .joint        = carriers[next.first] });
        for (auto child = children[next.first].rbegin(); child != children[next.first].rend(); ++child) {
            pending.emplace_back(*child, static_cast<std::uint32_t>(next.first));
        }
    }
    return chain;
}

vn::raw_ptr<const vn::robotics::workcell::Joint> carrierJoint(const vn::robotics::workcell::Device& device,
                                                              const vn::robotics::workcell::Link& link)
{
    for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device.joints()) {
        if (joint != nullptr && joint->childLink() == &link) {
            return joint;
        }
    }
    return nullptr;
}

} // namespace robotstudio::kit

#include <meshstudio/kit/Operations.hpp>

#include <cstdint>
#include <utility>
#include <vector>

namespace meshstudio::kit
{

OperationResult renameNode(vn::models::Model& model, const std::uint32_t node, const vn::String& name)
{
    OperationResult result;
    if (node >= model.nodes().size()) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the node index is out of range");
        return result;
    }
    if (model.nodes()[node].name == name) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the node already has that name");
        return result;
    }

    std::vector<vn::models::Model::Node> nodes(model.nodes().begin(), model.nodes().end());
    nodes[node].name = name;
    model.setNodes(std::move(nodes));
    result.ok      = true;
    result.changed = true;
    return result;
}

} // namespace meshstudio::kit

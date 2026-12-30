#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>

#include <vine/models/Model.hpp>

namespace meshstudio
{

/**
 * @brief Headless view visibility state: the model nodes the user hid and the effective visibility walk.
 *
 * @details
 * - Visibility is view state addressed by model node index, never a scene pointer, so it survives every scene
 *   rebuild and reload-independent content replacement. A hidden node hides its whole subtree (the same hard gate a
 *   hidden scene node applies), so the effective visibility walk stops there.
 * - The class knows no scene, graphics or Qt type: it holds model node indices and traverses a `models::Model`.
 *   `MeshRenderView` applies the set to its scene nodes and exposes the view API.
 */
class MeshVisibility {
  public:
    MeshVisibility() = default;

    /**
     * @brief Sets one model node's own hidden flag.
     *
     * @param index   Model node index.
     * @param visible false hides the node and its subtree.
     */
    void setVisible(std::uint32_t index, bool visible)
    {
        if (visible) {
            hidden_.erase(index);
        }
        else {
            hidden_.insert(index);
        }
    }

    /**
     * @brief Returns one model node's own hidden flag (an ancestor may still hide it effectively).
     *
     * @param index Model node index.
     * @return true when the node itself is not hidden.
     */
    bool isVisible(std::uint32_t index) const noexcept
    {
        return !hidden_.contains(index);
    }

    /// @return true when at least one node is hidden.
    bool hasHidden() const noexcept
    {
        return !hidden_.empty();
    }

    /**
     * @brief Clears every hidden node.
     *
     * @return true when at least one node was hidden.
     */
    bool showAll() noexcept
    {
        if (hidden_.empty()) {
            return false;
        }
        hidden_.clear();
        return true;
    }

    /// @return Hidden node indices; borrowed and valid until the next mutator call.
    const std::unordered_set<std::uint32_t>& hiddenNodes() const noexcept
    {
        return hidden_;
    }

    /**
     * @brief Returns the model node indices whose placement is effectively visible (no hidden ancestor).
     *
     * @details
     * - The traversal starts at the model root and stops at every hidden node, so a hidden node excludes its whole
     *   subtree. A node referenced by several parents (or by a cycle) is listed once, at its first visible visit.
     *
     * @param model Model to traverse; borrowed.
     * @return Unique visible node indices in pre-order (root first); empty when the model draws nothing visible.
     */
    std::vector<std::uint32_t> visibleNodes(const vn::models::Model& model) const
    {
        std::vector<std::uint32_t> visible;
        if (model.nodes().empty() || model.root() >= model.nodes().size()) {
            return visible;
        }
        std::vector<bool> visited(model.nodes().size(), false);
        const auto        visit = [&](auto&& self, const std::uint32_t index) -> void {
            if (index >= model.nodes().size() || visited[index] || hidden_.contains(index)) {
                return;
            }
            visited[index] = true;
            visible.push_back(index);
            for (const std::uint32_t child : model.nodes()[index].children) {
                self(self, child);
            }
        };
        visit(visit, model.root());
        return visible;
    }

  private:
    /// Hidden model node indices; an ancestor hides its subtree without listing every descendant.
    std::unordered_set<std::uint32_t> hidden_;
};

} // namespace meshstudio

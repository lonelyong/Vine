#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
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
     * @brief Returns the minimal hidden-node set that leaves only @p selected nodes and their ancestor paths visible.
     *
     * @details
     * - Visibility addresses a node's whole SUBTREE (`hide_selected` on a node hides its descendants too), so a
     *   selected node keeps its entire subtree visible - the same unit `hide_selected` would hide. Ancestors of a
     *   selected node stay visible as well, because hiding one would hide the selected node below it through the
     *   subtree gate. Every other branch reachable from the model root is hidden at its topmost unselected node.
     * - The walk is cycle-safe (a repeated node on the current path contributes no selected descendant) and treats a
     *   shared node's selection through every parent path.
     * - The result is computed over the MODEL, not over the current hidden set; the caller applies it on top of the
     *   existing visibility state so previously hidden branches stay hidden. Selected indices outside the model or
     *   unreachable from the root are ignored; an empty selection returns an empty plan.
     *
     * @param model    Model whose node tree is walked; borrowed.
     * @param selected Selected model node indices to keep visible; borrowed.
     * @return Unique node indices to hide, ascending; empty when nothing needs hiding or the selection is empty.
     */
    static std::vector<std::uint32_t> unselectedNodesToHide(const vn::models::Model& model,
                                                            std::span<const std::uint32_t> selected)
    {
        const std::vector<vn::models::Model::Node>& nodes = model.nodes();
        if (nodes.empty() || selected.empty() || model.root() >= nodes.size()) {
            return {};
        }
        std::vector<bool>          keep(nodes.size(), false);
        std::vector<bool>          selected_node(nodes.size(), false);
        std::vector<std::uint32_t> frontier;
        for (const std::uint32_t index : selected) {
            if (index < nodes.size() && !selected_node[index]) {
                selected_node[index] = true;
                keep[index]          = true;
                frontier.push_back(index);
            }
        }
        if (frontier.empty()) {
            return {};
        }

        // KEEP = selected nodes, every descendant of a selected node (the subtree hide_selected would hide), and
        // every ancestor that can reach a selected node (hiding it would hide the selected node through the subtree
        // gate). Reachability from the selected set handles shared and cyclic graphs without the memoized-DFS
        // trap: a node can be reached again through another path after a first path was pruned.
        std::vector<bool>          visited(nodes.size(), false);
        std::vector<std::uint32_t> work = frontier;
        for (const std::uint32_t index : frontier) {
            visited[index] = true;
        }
        while (!work.empty()) {
            const std::uint32_t index = work.back();
            work.pop_back();
            for (const std::uint32_t child : nodes[index].children) {
                if (child < nodes.size() && !visited[child]) {
                    visited[child] = true;
                    keep[child]    = true;
                    work.push_back(child);
                }
            }
        }

        std::vector<std::vector<std::uint32_t>> parents(nodes.size());
        for (std::size_t index = 0; index < nodes.size(); ++index) {
            for (const std::uint32_t child : nodes[index].children) {
                if (child < nodes.size()) {
                    parents[child].push_back(static_cast<std::uint32_t>(index));
                }
            }
        }
        std::fill(visited.begin(), visited.end(), false);
        work = frontier;
        for (const std::uint32_t index : frontier) {
            visited[index] = true;
        }
        while (!work.empty()) {
            const std::uint32_t index = work.back();
            work.pop_back();
            for (const std::uint32_t parent : parents[index]) {
                if (!visited[parent]) {
                    visited[parent] = true;
                    keep[parent]    = true;
                    work.push_back(parent);
                }
            }
        }

        if (!keep[model.root()]) {
            return {};
        }

        // Hide every topmost node that is not KEEP; a selected node keeps its whole subtree, so the walk stops there.
        // Hiding a topmost unneeded node cannot hide a KEEP node: a KEEP descendant of a selected node is reachable
        // from that selected node by its own path, and a KEEP ancestor of a selected node would make the node itself
        // KEEP. `walked` keeps shared nodes and cycles to one visit.
        std::vector<std::uint32_t> hidden;
        std::vector<bool>          walked(nodes.size(), false);
        work = { model.root() };
        while (!work.empty()) {
            const std::uint32_t index = work.back();
            work.pop_back();
            if (walked[index] || selected_node[index]) {
                continue;
            }
            walked[index] = true;
            for (const std::uint32_t child : nodes[index].children) {
                if (child >= nodes.size()) {
                    continue;
                }
                if (!keep[child]) {
                    hidden.push_back(child);
                }
                else if (!walked[child]) {
                    work.push_back(child);
                }
            }
        }
        std::sort(hidden.begin(), hidden.end());
        hidden.erase(std::unique(hidden.begin(), hidden.end()), hidden.end());
        return hidden;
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

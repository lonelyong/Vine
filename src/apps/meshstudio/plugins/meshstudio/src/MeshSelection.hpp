#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vine/appfw/Selection.hpp>
#include <meshstudio/kit/Operations.hpp>

namespace meshstudio
{

/// One selection action's intent; the framework vocabulary shared by every product.
using vn::appfw::SelectionMode;

/**
 * @brief Which selection set a click or selection action targets.
 *
 * @details
 * - `Node` is the model's structural-node domain (one or more selected nodes in this product) and `Triangle` is the
 *   triangle-address domain `(entry, triangle)`. MeshStudio is a mesh product; B-rep element domains belong to
 *   BrepStudio and are not part of this enum.
 */
enum class SelectionDomain : std::uint8_t
{
    Node     = 0,
    Triangle = 1,
};

/// Retention group of one selection domain: domains in one group retain their selections when the active domain moves.
enum class SelectionGroup : std::uint8_t
{
    Node     = 0,
    Triangle = 1,
};

/// Number of values of @ref SelectionDomain; the domain enum is dense from zero.
inline constexpr std::size_t kSelectionDomainCount = 2u;

/// Selection change facts over the product's domains.
using SelectionChange = vn::appfw::SelectionChange<SelectionDomain, kSelectionDomainCount>;

/// Domain layout: Node and Triangle are exclusive groups, so selecting in one clears the other.
inline constexpr vn::appfw::SelectionDomainLayout<SelectionDomain, SelectionGroup, kSelectionDomainCount>
  kMeshSelectionDomainLayout{
      std::array{ SelectionGroup::Node, SelectionGroup::Triangle }
  };

/// @return True when @p change touched the node domain.
inline constexpr bool hasNodeSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Node);
}

/// @return True when @p change touched the triangle domain.
inline constexpr bool hasTriangleSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Triangle);
}

/**
 * @brief The view's complete headless selection state: domain sets and the active domain.
 *
 * @details
 * - One owner for everything a click, chord, structure-panel row set or selection command changes. The framework
 *   `SelectionDomainState` applies the product layout once: `Node` and `Triangle` are exclusive groups, so
 *   selecting or activating a domain clears the other group.
 * - Both domains are ordered sets: node indices and `(entry, triangle)` addresses are kept ascending, so enumeration
 *   is deterministic and independent of click order. A single-node selection is simply a one-element node set.
 * - `Replace`/`Add`/`Toggle` address a domain and clear the other group; `Remove` is a pure deletion from its
 *   domain and never switches the active domain. The `Node`-mode triangle chord (`selectTriangleChord`) is a
 *   product shortcut: it clears the node selection but deliberately keeps the active domain unchanged so a
 *   following plain click still selects a node.
 * - Every mutating method returns a `SelectionChange` whose domain bits name exactly which sets changed; the view
 *   maps that value to its public signals, highlight refresh and frame request. Nothing else writes the state.
 */
class MeshSelection {
  public:
    MeshSelection() = default;

    /// @return The active selection domain.
    SelectionDomain activeDomain() const noexcept
    {
        return domains_.activeDomain();
    }

    /// @return The selected model node indices in ascending order.
    std::span<const std::uint32_t> selectedNodes() const noexcept
    {
        return selected_nodes_.values();
    }

    /// @return The selected triangles in ascending `(entry, triangle)` order.
    std::span<const kit::TriangleRef> selectedTriangles() const noexcept
    {
        return selected_triangles_.values();
    }

    /**
     * @brief Switches the active selection domain and applies the group-exclusivity rule.
     *
     * @param domain New active domain.
     * @return What changed.
     */
    SelectionChange setActiveDomain(SelectionDomain domain)
    {
        return domains_.activate(domain, [this](const SelectionDomain other) { return clearDomainStorage(other); });
    }

    /**
     * @brief Applies one selection mode to a single model node.
     *
     * @details
     * - `Replace`, `Add` and `Toggle` address the `Node` domain: they clear the triangle selection and make `Node`
     *   active. `Remove` only removes the node from its set and leaves the active domain untouched.
     *
     * @param index Model node index.
     * @param mode  Selection mode; defaults to replacing the node set.
     * @return What changed.
     */
    SelectionChange selectNode(std::uint32_t index, SelectionMode mode = SelectionMode::Replace)
    {
        const std::uint32_t single = index;
        return selectNodes(std::span<const std::uint32_t>(&single, 1u), mode);
    }

    /**
     * @brief Applies one selection mode to a set of model node indices.
     *
     * @details
     * - `Replace` makes the sorted unique @p indices the complete node set; `Add` and `Toggle` modify the set item
     *   by item; `Remove` deletes them. As with `selectNode`, all modes other than `Remove` address the `Node`
     *   domain, clearing the triangle selection and activating `Node`.
     * - Duplicate indices in @p indices collapse to one key; `Toggle` applies once per occurrence in order.
     *
     * @param indices Model node indices.
     * @param mode    Selection mode; defaults to replacing the node set.
     * @return What changed.
     */
    SelectionChange selectNodes(std::span<const std::uint32_t> indices, SelectionMode mode = SelectionMode::Replace)
    {
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Node, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        bool changed = false;
        switch (mode) {
            case SelectionMode::Replace: {
                std::vector<std::uint32_t> next(indices.begin(), indices.end());
                changed = selected_nodes_.assign(std::move(next));
                break;
            }
            case SelectionMode::Add:
                for (const std::uint32_t index : indices) {
                    const bool inserted = selected_nodes_.insert(index);
                    changed             = changed || inserted;
                }
                break;
            case SelectionMode::Remove:
                for (const std::uint32_t index : indices) {
                    const bool erased = selected_nodes_.erase(index);
                    changed           = changed || erased;
                }
                break;
            case SelectionMode::Toggle:
                for (const std::uint32_t index : indices) {
                    const bool toggled = selected_nodes_.apply(SelectionMode::Toggle, index);
                    changed            = changed || toggled;
                }
                break;
        }
        if (changed) {
            change.markDomainChanged(SelectionDomain::Node);
        }
        return change;
    }

    /// Clears the node selection only.
    SelectionChange clearNodeSelection()
    {
        SelectionChange change;
        if (selected_nodes_.clear()) {
            change.markDomainChanged(SelectionDomain::Node);
        }
        return change;
    }

    /**
     * @brief Selects, adds, toggles or removes one triangle.
     *
     * @details
     * - `Replace`/`Add`/`Toggle` address the `Triangle` domain: they clear the node selection and make `Triangle`
     *   active. `Remove` only removes the triangle from its set and leaves the active domain untouched.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry.
     * @param mode     Selection mode; defaults to replacing the triangle set.
     * @return What changed.
     */
    SelectionChange selectTriangle(std::uint32_t entry, std::uint32_t triangle, SelectionMode mode = SelectionMode::Replace)
    {
        const kit::TriangleRef single{ entry, triangle };
        return selectTriangles(std::span<const kit::TriangleRef>(&single, 1u), mode);
    }

    /**
     * @brief Applies one selection mode to a set of triangles.
     *
     * @details
     * - Mirrors `selectNodes()`: `Replace` makes the sorted unique @p triangles the complete triangle set, `Add`
     *   and `Toggle` modify the set item by item and `Remove` deletes them. Every mode other than `Remove` addresses
     *   the `Triangle` domain, clearing the node selection and activating `Triangle`.
     * - Duplicate references collapse to one key; `Toggle` applies once per occurrence in order.
     *
     * @param triangles Triangle addresses `(entry index, triangle ordinal)`.
     * @param mode      Selection mode; defaults to replacing the triangle set.
     * @return What changed.
     */
    SelectionChange selectTriangles(std::span<const kit::TriangleRef> triangles, SelectionMode mode = SelectionMode::Replace)
    {
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Triangle, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        bool changed = false;
        switch (mode) {
            case SelectionMode::Replace: {
                std::vector<kit::TriangleRef> next(triangles.begin(), triangles.end());
                changed = selected_triangles_.assign(std::move(next));
                break;
            }
            case SelectionMode::Add:
                for (const kit::TriangleRef& triangle : triangles) {
                    const bool inserted = selected_triangles_.insert(triangle);
                    changed             = changed || inserted;
                }
                break;
            case SelectionMode::Remove:
                for (const kit::TriangleRef& triangle : triangles) {
                    const bool erased = selected_triangles_.erase(triangle);
                    changed           = changed || erased;
                }
                break;
            case SelectionMode::Toggle:
                for (const kit::TriangleRef& triangle : triangles) {
                    const bool toggled = selected_triangles_.apply(SelectionMode::Toggle, triangle);
                    changed            = changed || toggled;
                }
                break;
        }
        if (changed) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /**
     * @brief Applies one selection mode to the triangle chord while keeping the active domain unchanged.
     *
     * @details
     * - This is the product's `Node`-mode Control-click shortcut: the triangle set is edited and the node selection
     *   is cleared, but the active domain stays whatever the user had selected. A following plain click therefore
     *   still selects a node. Switching the active domain later clears the chord selection through the normal
     *   group rule; `Remove` on the chord does not clear other domains.
     *
     * @param entry    Entry index into the model's meshes.
     * @param triangle Triangle ordinal inside that entry.
     * @param mode     Selection mode; defaults to toggling the triangle.
     * @return What changed.
     */
    SelectionChange selectTriangleChord(std::uint32_t entry, std::uint32_t triangle,
                                        SelectionMode mode = SelectionMode::Toggle)
    {
        SelectionChange change;
        if (mode != SelectionMode::Remove) {
            if (clearDomainStorage(SelectionDomain::Node)) {
                change.markDomainChanged(SelectionDomain::Node);
            }
        }
        if (selected_triangles_.apply(mode, kit::TriangleRef{ entry, triangle })) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /// Clears the triangle selection.
    SelectionChange clearTriangleSelection()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Triangle)) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /// Clears every selection fact (nodes and triangles); the active domain is kept.
    SelectionChange clearAll()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Node)) {
            change.markDomainChanged(SelectionDomain::Node);
        }
        if (clearDomainStorage(SelectionDomain::Triangle)) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

  private:
    bool clearDomainStorage(SelectionDomain domain)
    {
        switch (domain) {
        case SelectionDomain::Node:
            return selected_nodes_.clear();
        case SelectionDomain::Triangle:
            return selected_triangles_.clear();
        }
        return false;
    }

    vn::appfw::SelectionSet<std::uint32_t>    selected_nodes_;
    vn::appfw::SelectionSet<kit::TriangleRef> selected_triangles_;
    vn::appfw::SelectionDomainState<SelectionDomain, SelectionGroup, kSelectionDomainCount> domains_{
        kMeshSelectionDomainLayout, SelectionDomain::Node
    };
};

} // namespace meshstudio

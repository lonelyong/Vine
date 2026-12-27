#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
 * - `Part` is the model-node placement domain (one selected node in this product) and `Triangle` is the
 *   triangle-address domain `(entry, triangle)`. MeshStudio is a mesh product; B-rep element domains belong to
 *   BrepStudio and are not part of this enum.
 */
enum class SelectionDomain : std::uint8_t
{
    Part     = 0,
    Triangle = 1,
};

/// Retention group of one selection domain: domains in one group retain their selections when the active domain moves.
enum class SelectionGroup : std::uint8_t
{
    Part     = 0,
    Triangle = 1,
};

/// Number of values of @ref SelectionDomain; the domain enum is dense from zero.
inline constexpr std::size_t kSelectionDomainCount = 2u;

/// Selection change facts over the product's domains.
using SelectionChange = vn::appfw::SelectionChange<SelectionDomain, kSelectionDomainCount>;

/// Domain layout: Part and Triangle are exclusive groups, so selecting in one clears the other.
inline constexpr vn::appfw::SelectionDomainLayout<SelectionDomain, SelectionGroup, kSelectionDomainCount>
  kModelSelectionDomainLayout{
      std::array{ SelectionGroup::Part, SelectionGroup::Triangle }
  };

/// @return True when @p change touched the node/part domain.
inline constexpr bool hasNodeSelectionChange(const SelectionChange& change) noexcept
{
    return change.domainChanged(SelectionDomain::Part);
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
 * - One owner for everything a click, chord, structure-panel row or selection command changes. The framework
 *   `SelectionDomainState` applies the product layout once: `Part` and `Triangle` are exclusive groups, so
 *   selecting or activating a domain clears the other group.
 * - `Replace`/`Add`/`Toggle` address a domain and clear the other group; `Remove` is a pure deletion from its
 *   domain and never switches the active domain. The `Part`-mode triangle chord (`selectTriangleChord`) is a
 *   product shortcut: it clears the node selection but deliberately keeps the active domain unchanged so a
 *   following plain click still selects a part.
 * - Every mutating method returns a `SelectionChange` whose domain bits name exactly which sets changed; the view
 *   maps that value to its public signals, highlight refresh and frame request. Nothing else writes the state.
 */
class ModelSelection {
  public:
    ModelSelection() = default;

    /// @return The active selection domain.
    [[nodiscard]] SelectionDomain activeDomain() const noexcept
    {
        return domains_.activeDomain();
    }

    /// @return The selected model node index, or null when no node is selected.
    [[nodiscard]] std::optional<std::uint32_t> selectedNode() const noexcept
    {
        return selected_node_;
    }

    /// @return The selected triangles in ascending `(entry, triangle)` order.
    [[nodiscard]] std::span<const kit::TriangleRef> selectedTriangles() const noexcept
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
     * @brief Selects one model node, or clears the node selection with an empty optional.
     *
     * @details
     * - A node selection is a `Part`-domain act: it clears the triangle selection and makes `Part` active.
     *
     * @param index Model node index, or null to clear.
     * @return What changed.
     */
    SelectionChange selectNode(std::optional<std::uint32_t> index)
    {
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Part, SelectionMode::Replace, [this](const SelectionDomain other) {
              return clearDomainStorage(other);
          });
        if (selected_node_ != index) {
            selected_node_ = index;
            change.markDomainChanged(SelectionDomain::Part);
        }
        return change;
    }

    /// Clears the node selection only.
    SelectionChange clearNodeSelection()
    {
        SelectionChange change;
        if (selected_node_.has_value()) {
            selected_node_.reset();
            change.markDomainChanged(SelectionDomain::Part);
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
        SelectionChange change = domains_.prepareSelection(
          SelectionDomain::Triangle, mode, [this](const SelectionDomain other) { return clearDomainStorage(other); });
        if (selected_triangles_.apply(mode, kit::TriangleRef{ entry, triangle })) {
            change.markDomainChanged(SelectionDomain::Triangle);
        }
        return change;
    }

    /**
     * @brief Applies one selection mode to the triangle chord while keeping the active domain unchanged.
     *
     * @details
     * - This is the product's `Part`-mode Control-click shortcut: the triangle set is edited and the node selection
     *   is cleared, but the active domain stays whatever the user had selected. A following plain click therefore
     *   still selects a part. Switching the active domain later clears the chord selection through the normal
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
            if (clearDomainStorage(SelectionDomain::Part)) {
                change.markDomainChanged(SelectionDomain::Part);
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

    /// Clears every selection fact (node and triangles); the active domain is kept.
    SelectionChange clearAll()
    {
        SelectionChange change;
        if (clearDomainStorage(SelectionDomain::Part)) {
            change.markDomainChanged(SelectionDomain::Part);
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
        case SelectionDomain::Part:
            if (!selected_node_.has_value()) {
                return false;
            }
            selected_node_.reset();
            return true;
        case SelectionDomain::Triangle:
            return selected_triangles_.clear();
        }
        return false;
    }

    std::optional<std::uint32_t>              selected_node_;
    vn::appfw::SelectionSet<kit::TriangleRef> selected_triangles_;
    vn::appfw::SelectionDomainState<SelectionDomain, SelectionGroup, kSelectionDomainCount> domains_{
        kModelSelectionDomainLayout, SelectionDomain::Part
    };
};

} // namespace meshstudio

#pragma once

#include "brep_global.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/math/Matrix4x4.hpp>

#include "Part.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Stable identity of one shared assembly definition inside a source snapshot.
 *
 * @details
 * - A definition owns occurrences, which reference part definitions or other assembly definitions. Repeated
 *   occurrences reference the same definition id without copying its contents; zero is invalid.
 */
class AssemblyId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr AssemblyId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr AssemblyId(Value value) noexcept
      : value_(value)
    {}

    /**
     * @brief Returns the numeric value.
     *
     * @return The value; zero when unset.
     */
    constexpr Value value() const noexcept
    {
        return value_;
    }

    /**
     * @brief Reports whether the id is set.
     *
     * @return true when the value is non-zero.
     */
    constexpr bool isValid() const noexcept
    {
        return value_ != 0;
    }

    friend constexpr auto operator<=>(const AssemblyId&, const AssemblyId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief Stable identity of one occurrence inside an assembly definition.
 *
 * @details
 * - An occurrence id is unique within its owning `AssemblyDefinition`. Because one definition can be referenced by
 *   several parent occurrences, an occurrence id alone is not a placement identity; an `OccurrencePath` from the
 *   snapshot root names one expanded placement. Zero is invalid.
 */
class OccurrenceId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr OccurrenceId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr OccurrenceId(Value value) noexcept
      : value_(value)
    {}

    /**
     * @brief Returns the numeric value.
     *
     * @return The value; zero when unset.
     */
    constexpr Value value() const noexcept
    {
        return value_;
    }

    /**
     * @brief Reports whether the id is set.
     *
     * @return true when the value is non-zero.
     */
    constexpr bool isValid() const noexcept
    {
        return value_ != 0;
    }

    friend constexpr auto operator<=>(const OccurrenceId&, const OccurrenceId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief The occurrence ids from an assembly snapshot root to one expanded placement.
 *
 * @details
 * - The empty path names the root assembly node. Each appended `OccurrenceId` descends one occurrence edge, so the
 *   same shared assembly definition instanced twice yields two distinct paths even though the occurrence ids inside
 *   the definition are the same.
 */
class VN_BREP_API OccurrencePath {
  public:
    /// Constructs the root/empty path.
    OccurrencePath() = default;

    /**
     * @brief Constructs a path from ordered occurrence ids.
     *
     * @param ids Occurrence ids from the snapshot root toward the placement.
     */
    explicit OccurrencePath(std::vector<OccurrenceId> ids);

    /**
     * @brief Reports whether this is the root/empty path.
     *
     * @return true when no occurrence id is present.
     */
    bool empty() const noexcept;

    /**
     * @brief Returns the number of occurrence edges on this path.
     *
     * @return Path depth; zero for the root path.
     */
    std::size_t depth() const noexcept;

    /**
     * @brief Returns the ordered occurrence ids.
     *
     * @return Borrowed occurrence ids from root toward the placement.
     */
    std::span<const OccurrenceId> ids() const noexcept;

    /**
     * @brief Returns a copy of this path with one more occurrence appended.
     *
     * @param id Occurrence id to descend through.
     * @return The extended path.
     */
    [[nodiscard]] OccurrencePath appended(OccurrenceId id) const;

    friend bool operator==(const OccurrencePath&, const OccurrencePath&) = default;

    friend auto operator<=>(const OccurrencePath&, const OccurrencePath&) = default;

  private:
    std::vector<OccurrenceId> ids_;
};

/// Hash of an `OccurrencePath` for display-map and visibility lookup tables.
struct VN_BREP_API OccurrencePathHash {
    /**
     * @brief Hashes one occurrence path.
     *
     * @param path Path to hash.
     * @return Combined hash value.
     */
    std::size_t operator()(const OccurrencePath& path) const noexcept;
};

/**
 * @brief What one occurrence places: exactly one shared part or shared assembly definition.
 *
 * @details
 * - The variant makes the "exactly one target" source invariant structural: an occurrence can never name both kinds.
 *   A default-constructed target holds an invalid `PartId` until it is assigned; validation refuses an invalid
 *   target id.
 */
using OccurrenceTarget = std::variant<PartId, AssemblyId>;

/**
 * @brief One occurrence of a part definition or a shared assembly definition.
 *
 * @details
 * - `target` places geometry (`PartId`) or another shared definition (`AssemblyId`). `id` is unique inside the owning
 *   `AssemblyDefinition`.
 * - `transform` is the occurrence's local transform relative to its owning definition.
 */
struct Occurrence {
    OccurrenceId                   id;        ///< Stable occurrence id inside the owning definition.
    vn::String                     name;      ///< Occurrence/instance name; may be empty.
    vn::math::Mat4d                transform; ///< Local transform relative to the parent definition.
    OccurrenceTarget               target;    ///< Referenced part or shared assembly definition.

    /**
     * @brief Reports whether this occurrence places a part definition.
     *
     * @return true when `target` holds a `PartId`.
     */
    bool placesPart() const noexcept
    {
        return std::holds_alternative<PartId>(target);
    }

    /**
     * @brief Reports whether this occurrence places a shared assembly definition.
     *
     * @return true when `target` holds an `AssemblyId`.
     */
    bool placesAssembly() const noexcept
    {
        return std::holds_alternative<AssemblyId>(target);
    }

    /**
     * @brief Returns the placed part definition id when this is a part occurrence.
     *
     * @return The part id, or no value when this occurrence places an assembly definition.
     */
    std::optional<PartId> part() const noexcept
    {
        const PartId* value = std::get_if<PartId>(&target);
        return value != nullptr ? std::optional<PartId>(*value) : std::nullopt;
    }

    /**
     * @brief Returns the placed shared assembly definition id when this is an assembly occurrence.
     *
     * @return The assembly id, or no value when this occurrence places a part definition.
     */
    std::optional<AssemblyId> assembly() const noexcept
    {
        const AssemblyId* value = std::get_if<AssemblyId>(&target);
        return value != nullptr ? std::optional<AssemblyId>(*value) : std::nullopt;
    }
};

/**
 * @brief A shared, named product-structure definition holding occurrences.
 *
 * @details
 * - An assembly definition is a reusable subtree. Occurrences reference part definitions or other assembly
 *   definitions by id, so repeated references share the definition without copying its nodes. Cycles are invalid and
 *   refused by validation/projection.
 */
class VN_BREP_API AssemblyDefinition {
  public:
    /**
     * @brief Constructs an assembly definition.
     *
     * @param id          Stable definition id.
     * @param name        Definition name; may be empty.
     * @param occurrences Occurrences in product-tree order.
     */
    AssemblyDefinition(AssemblyId id, vn::String name, std::vector<Occurrence> occurrences);

    /**
     * @brief Returns the stable definition id.
     *
     * @return The assembly definition id.
     */
    AssemblyId id() const noexcept;

    /**
     * @brief Returns the definition name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the occurrences of this definition.
     *
     * @return Borrowed occurrences in product-tree order.
     */
    std::span<const Occurrence> occurrences() const noexcept;

    /**
     * @brief Resolves one occurrence by its id inside this definition.
     *
     * @param id Occurrence id to look up.
     * @return Borrowed occurrence, or null when this definition has no such occurrence.
     */
    vn::rptr<const Occurrence> occurrence(OccurrenceId id) const noexcept;

  private:
    AssemblyId                 id_;
    vn::String                 name_;
    std::vector<Occurrence>    occurrences_;
};

/**
 * @brief The immutable editable source snapshot of a B-rep product.
 *
 * @details
 * - The snapshot owns shared part definitions and shared assembly definitions, referenced by stable ids. The root is
 *   an `AssemblyId` definition; a synthetic root definition can hold several free top-level products. The structure
 *   is a definition graph (DAG), not a flattened shape or a copied tree: editing a definition affects every placement
 *   that reaches it.
 * - A snapshot is immutable after construction; an edit constructs a new snapshot sharing every unchanged
 *   definition, part and body. Definitions and parts are kept in ascending id order for deterministic lookup.
 */
class VN_BREP_API Assembly {
  public:
    /**
     * @brief Constructs an empty assembly snapshot.
     */
    Assembly();

    /**
     * @brief Constructs an assembly snapshot.
     *
     * @param root        Root assembly definition id; must name an entry in @p definitions for a filled snapshot.
     * @param definitions Shared assembly definitions; sorted by definition id.
     * @param parts       Shared part definitions; sorted by part id.
     */
    Assembly(AssemblyId root, std::vector<vn::sptr<const AssemblyDefinition>> definitions,
             std::vector<vn::sptr<const Part>> parts);

    /**
     * @brief Returns the root assembly definition id.
     *
     * @return The root id; invalid for an empty/default snapshot.
     */
    AssemblyId root() const noexcept;

    /**
     * @brief Returns the shared assembly definitions.
     *
     * @return Definitions in ascending id order.
     */
    std::span<const vn::sptr<const AssemblyDefinition>> definitions() const noexcept;

    /**
     * @brief Returns the shared part definitions.
     *
     * @return Parts in ascending id order.
     */
    std::span<const vn::sptr<const Part>> parts() const noexcept;

    /**
     * @brief Resolves one assembly definition by stable id.
     *
     * @param id Assembly definition id to look up.
     * @return Borrowed definition, or null when absent.
     */
    vn::rptr<const AssemblyDefinition> definition(AssemblyId id) const noexcept;

    /**
     * @brief Resolves one part definition by stable id.
     *
     * @param id Part definition id to look up.
     * @return Borrowed part, or null when absent.
     */
    vn::rptr<const Part> part(PartId id) const noexcept;

    /**
     * @brief Finds one assembly definition's dense storage index.
     *
     * @param id Assembly definition id to look up.
     * @return Dense index, or no value when absent.
     */
    std::optional<std::uint32_t> definitionIndex(AssemblyId id) const noexcept;

    /**
     * @brief Finds one part definition's dense storage index.
     *
     * @param id Part definition id to look up.
     * @return Dense index, or no value when absent.
     */
    std::optional<std::uint32_t> partIndex(PartId id) const noexcept;

  private:
    AssemblyId                                         root_;
    std::vector<vn::sptr<const AssemblyDefinition>>    definitions_;
    std::vector<vn::sptr<const Part>>                  parts_;
};

/**
 * @brief Validates one immutable assembly snapshot against the source graph invariants.
 *
 * @details
 * - The check is the one shared by `AssemblyEdit::commit()` and tessellation: it verifies the root definition, stable
 *   id validity and uniqueness for definitions, parts, bodies and element tables, non-empty valid body shapes and
 *   topology, occurrence targets and ids, and acyclicity of the definition graph.
 * - The check is read-only and backend-independent at the API level; with the OpenCASCADE backend compiled in it also
 *   rejects a body whose opaque shape holds a null `TopoDS_Shape`.
 *
 * @param assembly Snapshot to validate; borrowed.
 * @return An empty string when the snapshot is valid, or an English diagnostic naming the first violated invariant.
 */
[[nodiscard]] VN_BREP_API vn::String validateAssembly(const Assembly& assembly);

VN_BREP_NS_END

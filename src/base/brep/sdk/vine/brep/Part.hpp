#pragma once

#include "brep_global.hpp"

#include <compare>
#include <cstdint>
#include <span>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>

#include "Body.hpp"

VN_BREP_NS_BEGIN

/**
 * @brief Stable identity of one shared part definition inside a source snapshot.
 *
 * @details
 * - `PartId` names the definition across assembly snapshots and edits; a part's held bodies each carry their own
 *   stable `BodyId`. Zero is invalid.
 */
class PartId {
  public:
    using Value = std::uint64_t;

    /// Constructs an unset id (value zero).
    constexpr PartId() noexcept = default;

    /**
     * @brief Constructs an id from its numeric value.
     *
     * @param value Numeric identity; zero means unset.
     */
    explicit constexpr PartId(Value value) noexcept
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

    friend constexpr auto operator<=>(const PartId&, const PartId&) noexcept = default;

  private:
    Value value_{ 0 };
};

/**
 * @brief A named, shared part definition holding one or more bodies.
 *
 * @details
 * - Assembly occurrences reference a part definition by `PartId`; they do not copy its bodies. Editing the definition
 *   changes every placement, while per-instance overrides require an explicit unique copy.
 * - Bodies are kept in ascending `BodyId` order so lookup and derived projection do not depend on insertion order.
 */
class VN_BREP_API Part {
  public:
    /**
     * @brief Constructs a part definition.
     *
     * @param id     Stable part definition id.
     * @param name   Part name; may be empty.
     * @param bodies Bodies of the part in its local space; sorted by body id.
     */
    Part(PartId id, vn::String name, std::vector<vn::sptr<const Body>> bodies);

    /**
     * @brief Returns the stable part definition id.
     *
     * @return The part id.
     */
    PartId id() const noexcept;

    /**
     * @brief Returns the part name.
     *
     * @return The name; empty when unnamed.
     */
    const vn::String& name() const noexcept;

    /**
     * @brief Returns the bodies of the part.
     *
     * @return Borrowed body list in ascending body id order.
     */
    std::span<const vn::sptr<const Body>> bodies() const noexcept;

    /**
     * @brief Resolves one body by stable id.
     *
     * @param id Body definition id to look up.
     * @return Borrowed body revision, or null when this part has no such body.
     */
    vn::rptr<const Body> body(BodyId id) const noexcept;

  private:
    PartId                              id_;
    vn::String                          name_;
    std::vector<vn::sptr<const Body>>   bodies_;
};

VN_BREP_NS_END

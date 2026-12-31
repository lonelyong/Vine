#pragma once
#include "graphics_global.hpp"

#include <cstdint>

VN_GRAPHICS_NS_BEGIN

/**
 * @brief The identity of one contributor's rows in a pass table.
 *
 * @details
 * - A SCOPE IS A TOKEN, NOT AN ADDRESS (`G1` / `G4` / `G10`): a contributor that states passes through a scoped plan
 *   names them with this value, and the table keys its rows by it. The token is minted once and never reused - a
 *   later object at the same address has a different scope - so an address cannot silently inherit another
 *   contributor's rows and a deferred take-back has nothing to guess.
 * - WHAT IT IS NOT: a plan's merge mode (`PlanScope`) or the whole-session form (an overload without a scope). The
 *   invalid value is the one `PassScope{}` produces; a valid token has a non-zero value. `isValid()` is the one test.
 * - CHEAP TO COPY: 8 bytes, compared by value, carried in table entries and deferred take-backs. The token carries no
 *   registry, no allocation and no shared ownership; creating one is a relaxed atomic increment.
 *
 * @note The token is process-unique, not engine-local. A scope used with one engine's table names nothing in another
 *       engine, and that is the intended meaning of "one contributor's rows" - there is no need to register a scope
 *       before using it.
 */
class VN_GRAPHICS_API PassScope {
  public:
    /** @brief Constructs the invalid scope (names no rows). */
    constexpr PassScope() noexcept = default;

    /**
     * @brief Mints a fresh scope identity.
     *
     * @details
     * - The value is unique for the lifetime of the process: a scope never becomes valid again and a destroyed
     *   contributor's token cannot be inherited by a later allocation.
     *
     * @return A valid scope.
     */
    static PassScope create() noexcept;

    /**
     * @brief Gets the opaque token value.
     *
     * @return The non-zero token, or 0 for the invalid scope.
     */
    constexpr std::uint64_t value() const noexcept
    {
        return id_;
    }

    /**
     * @brief Gets whether this scope names a contributor.
     *
     * @return true when the scope is valid (minted or copied from a minted scope).
     */
    constexpr bool isValid() const noexcept
    {
        return id_ != 0;
    }

    /**
     * @brief Compares two scope identities.
     *
     * @param other Scope to compare with.
     * @return true when both carry the same token.
     */
    friend constexpr bool operator==(PassScope left, PassScope right) noexcept = default;

  private:
    explicit constexpr PassScope(std::uint64_t id) noexcept
      : id_(id)
    {}

    std::uint64_t id_{ 0 };
};

VN_GRAPHICS_NS_END

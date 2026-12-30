#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vine/graphics/RenderState.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/// Mixes one word into a batch hash (`DrawBatchRecipe::hash` and the batch selector's recipe key share it).
inline void mixBatchHash(std::size_t& hash, const std::uint64_t value) noexcept
{
    hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
}

template <class T>
inline void mixBatchValue(std::size_t& hash, const T& value) noexcept
{
    mixBatchHash(hash, static_cast<std::uint64_t>(value));
}

template <class T>
inline void mixBatchOptional(std::size_t& hash, const std::optional<T>& value) noexcept
{
    mixBatchHash(hash, value.has_value() ? 1U : 0U);
    if (value.has_value()) {
        mixBatchValue(hash, *value);
    }
}

/**
 * @brief Mixes one float the way `RenderState::operator==` compares it: signed zero is normalized.
 *
 * @param hash  Seeded hash to mix into.
 * @param value Float value to hash.
 */
inline void mixBatchFloat(std::size_t& hash, const float value) noexcept
{
    // C++ equality treats -0.0f and +0.0f as equal; hashing their bit patterns would give equal values different
    // hashes. Normalize zero and hash every other value by its exact bits (matching the exact float comparison).
    const std::uint32_t bits = value == 0.0F ? 0U : std::bit_cast<std::uint32_t>(value);
    mixBatchHash(hash, bits);
}

inline void mixBatchOptionalFloat(std::size_t& hash, const std::optional<float>& value) noexcept
{
    mixBatchHash(hash, value.has_value() ? 1U : 0U);
    if (value.has_value()) {
        mixBatchFloat(hash, *value);
    }
}

/**
 * @brief Hashes every field of @p state that @ref RenderState::operator== compares.
 *
 * @details
 * - ONE FIELD LIST for the public recipe hash and the selector's internal recipe key; a render-state item added to
 *   `RenderState` is added here once instead of in two translation units that can drift.
 * - Floats hash by their bit pattern (`std::bit_cast`) with signed zero normalized, so every pair the state
 *   comparison treats as equal hashes equal.
 *
 * @param hash  Seeded hash to mix into.
 * @param state Authored render state to hash.
 */
inline void hashBatchRenderState(std::size_t& hash, const RenderState& state) noexcept
{
    mixBatchHash(hash, state.depth.has_value() ? 1U : 0U);
    if (state.depth.has_value()) {
        mixBatchHash(hash, state.depth->test ? 1U : 0U);
        mixBatchHash(hash, state.depth->write ? 1U : 0U);
        mixBatchHash(hash, static_cast<std::uint64_t>(state.depth->compare));
    }
    mixBatchOptional(hash, state.cullMode);
    mixBatchHash(hash, state.blend.has_value() ? 1U : 0U);
    if (state.blend.has_value()) {
        mixBatchHash(hash, state.blend->enabled ? 1U : 0U);
        mixBatchHash(hash, static_cast<std::uint64_t>(state.blend->src));
        mixBatchHash(hash, static_cast<std::uint64_t>(state.blend->dst));
    }
    mixBatchOptional(hash, state.polygonMode);
    mixBatchHash(hash, state.polygonOffset.has_value() ? 1U : 0U);
    if (state.polygonOffset.has_value()) {
        mixBatchFloat(hash, state.polygonOffset->factor);
        mixBatchFloat(hash, state.polygonOffset->units);
    }
    mixBatchOptionalFloat(hash, state.pointSize);
    mixBatchOptionalFloat(hash, state.lineWidth);
}

} // namespace detail

VN_GRAPHICS_NS_END

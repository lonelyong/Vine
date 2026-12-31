#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <vine/graphics/ContentId.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace detail {

/**
 * @brief Mixes 64 bits for an open-addressing table slot (the SplitMix64 finalizer).
 *
 * @details
 * - Sequential `ContentRef`s and aligned addresses differ in only a few low bits, so using a key directly would
 *   cluster every row at the front of the table and turn a constant-time probe into a linear walk. The finalizer
 *   spreads those inputs across the whole word without requiring a stateful hash seed.
 *
 * @param value Bits to mix.
 * @return The mixed bits.
 */
inline std::size_t mixHash(std::uint64_t value) noexcept
{
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return static_cast<std::size_t>(value);
}

/**
 * @brief Mixes a content identity into one word before a table's final hash pass.
 *
 * @param ref The identity to mix.
 * @return The mixed bits (before the table's final `mixHash`).
 */
inline std::uint64_t mixContentRef(const vn::graphics::ContentRef& ref) noexcept
{
    return ref.id.bits() ^ (ref.revision * 0x9E3779B97F4A7C15ULL);
}

/**
 * @brief Hashes any pointer key for an `EpochTable` slot.
 */
struct PointerHash {
    /**
     * @brief Returns the mixed address bits.
     *
     * @param pointer The address to hash.
     * @return The slot hash.
     */
    std::size_t operator()(const void* const pointer) const noexcept
    {
        return mixHash(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer)));
    }
};

/**
 * @brief Hashes a content identity for an `EpochTable` slot.
 */
struct ContentRefHash {
    /**
     * @brief Returns the mixed identity bits.
     *
     * @param ref The identity to hash.
     * @return The slot hash.
     */
    std::size_t operator()(const vn::graphics::ContentRef& ref) const noexcept
    {
        return mixHash(mixContentRef(ref));
    }
};

/**
 * @brief A reusable frame-scoped open-addressing index whose rows are retired by epoch.
 *
 * @details
 * - WHY THIS EXISTS. Frame-scoped lookups (a geometry resolved twice by one frame, a share kept once per entry, a
 *   material block written once per frame) are cleared at every frame boundary but must not allocate every frame.
 *   A flat table keeps its capacity across frames, and `clear()` advances a generation stamp instead of walking
 *   rows, so "between frames" stays O(1) and a steady frame allocates no storage.
 * - ONE OWNER, NOT SHARED. This is a per-driver/pass book (see `FrameAdmissions` and `ContentDraw`): it has no lock
 *   and is driven from the thread that records the frame. Each driver owns its own instance.
 * - COLLISION RULE. Linear probing with a power-of-two capacity and a 70% growth threshold keeps the common probe
 *   at one or two slots. `insertOrAssign` probes before deciding to grow, so updating an existing key never
 *   reallocates the table. `probes()` counts every slot inspected by a lookup or insert as the deterministic cost
 *   witness; rebuilding during a growth is internal housekeeping and is not counted.
 * - EPOCH RETIREMENT. A slot is live only when its stamp equals the current epoch. `clear()` increments the epoch;
 *   stale keys and values are dead immediately and are overwritten by later inserts. On the 64-bit wrap (practically
 *   unreachable) the stamps are reset once, so wrap cannot make a stale row live again.
 *
 * @note Keys and values are small frame facts (`ContentRef`, a borrow address, a material key, a slice offset).
 *       The table owns copies; it never owns the objects they name.
 *
 * @warning NOT thread-safe and NOT shared: one frame driver or recorder drives it on one thread.
 *
 * @tparam Key  Key value compared with `operator==`; stored by copy.
 * @tparam Value Value stored beside the key; empty types cost no space when the compiler honours
 *              `[[no_unique_address]]`.
 * @tparam Hash Callable with `(const Key&)` returning `std::size_t`.
 */
template <typename Key, typename Value, typename Hash>
class EpochTable final {
  public:
    /** @brief The answer to an insert: the slot's value and whether this call created the row. */
    struct Inserted {
        Value* value{ nullptr }; ///< The slot's value (valid until the next insert/clear).
        bool   inserted{ false }; ///< true when the key was absent and the row was created.
    };

  public:
    EpochTable() = default;

    EpochTable(const EpochTable&)            = delete;
    EpochTable& operator=(const EpochTable&) = delete;

  public:
    /**
     * @brief Finds the value stored under @p key in the current epoch.
     *
     * @param key The key to look up.
     * @return The stored value, or null when this epoch has no row for @p key.
     */
    Value* find(const Key& key) noexcept
    {
        if (slots_.empty() || live_ == 0U) {
            return nullptr;
        }
        const Probe probe = locate(key);
        return probe.found ? &slots_[probe.index].value : nullptr;
    }

    /**
     * @brief Gets the const value stored under @p key in the current epoch (see the mutable overload).
     *
     * @param key The key to look up.
     * @return The stored value, or null when this epoch has no row for @p key.
     */
    const Value* find(const Key& key) const noexcept
    {
        if (slots_.empty() || live_ == 0U) {
            return nullptr;
        }
        const Probe probe = locate(key);
        return probe.found ? &slots_[probe.index].value : nullptr;
    }

    /**
     * @brief Inserts @p key with @p value only when the current epoch does not already hold the key.
     *
     * @param key   The key to insert.
     * @param value The value to store when no row exists.
     * @return The existing slot (with `inserted == false`) or the new slot (with `inserted == true`).
     */
    Inserted tryEmplace(const Key& key, Value value)
    {
        return place(key, std::move(value), false);
    }

    /**
     * @brief Inserts @p key or updates its value when the current epoch already holds the key.
     *
     * @param key   The key to insert or update.
     * @param value The value to store.
     * @return The slot and whether this call created the row.
     */
    Inserted insertOrAssign(const Key& key, Value value)
    {
        return place(key, std::move(value), true);
    }

    /**
     * @brief Retires every row in O(1) while keeping the table's storage for the next frame.
     */
    void clear() noexcept
    {
        live_ = 0U;
        ++epoch_;
        if (epoch_ == 0U) {
            for (Slot& slot : slots_) {
                slot.stamp = 0U;
            }
            epoch_ = 1U;
        }
    }

    /**
     * @brief Gets how many rows are live in the current epoch.
     *
     * @return The live row count.
     */
    std::size_t size() const noexcept
    {
        return live_;
    }

    /**
     * @brief Gets the slots inspected by lookups and inserts over this table's lifetime.
     *
     * @return The cumulative probe count.
     */
    std::uint64_t probes() const noexcept
    {
        return probes_;
    }

  private:
    struct Slot {
        Key           key{};
        [[no_unique_address]] Value value{};
        std::uint64_t stamp{ 0U };
    };

    struct Probe {
        std::size_t index{ 0U };
        bool        found{ false };
    };

    /// The smallest table allocated; every capacity is a power of two so `index & (size - 1)` wraps cheaply.
    static constexpr std::size_t kMinSlots = 16U;

    /**
     * @brief Locates @p key, or the first empty slot where it would be inserted.
     *
     * @details
     * - The caller has checked `slots_` is non-empty. The table never exceeds 70% occupancy, so an empty slot is
     *   guaranteed to exist before the probe wraps.
     *
     * @param key The key to locate.
     * @return The slot index and whether the key was found.
     */
    Probe locate(const Key& key) const noexcept
    {
        const std::size_t mask  = slots_.size() - 1U;
        std::size_t       index = hash_(key) & mask;
        for (;;) {
            const Slot& slot = slots_[index];
            ++probes_;
            if (slot.stamp != epoch_) {
                return Probe{ index, false };
            }
            if (slot.key == key) {
                return Probe{ index, true };
            }
            index = (index + 1U) & mask;
        }
    }

    /**
     * @brief Places @p key, growing only when a NEW row would cross the 70% threshold.
     *
     * @param key            The key to place.
     * @param value          The value to store.
     * @param assign_existing Whether an existing row's value is replaced.
     * @return The slot and whether this call created it.
     */
    Inserted place(const Key& key, Value value, const bool assign_existing)
    {
        if (slots_.empty()) {
            rehash(kMinSlots);
        }
        Probe probe = locate(key);
        if (!probe.found && (live_ + 1U) * 10U > slots_.size() * 7U) {
            rehash(slots_.size() * 2U);
            probe = locate(key); // a rehash preserves the live rows and capacity is larger, so the key is still absent
        }
        Slot& slot = slots_[probe.index];
        if (!probe.found) {
            slot.key   = key;
            slot.value = std::move(value);
            slot.stamp = epoch_;
            ++live_;
            return Inserted{ &slot.value, true };
        }
        if (assign_existing) {
            slot.value = std::move(value);
        }
        return Inserted{ &slot.value, false };
    }

    /**
     * @brief Rebuilds the slot table at @p capacity, keeping only rows in the current epoch.
     *
     * @details
     * - The replacement is built completely before the old storage is released, so an allocation failure leaves the
     *   table unchanged. Rebuilding does not count as a probe: it is a growth event, not a frame lookup.
     *
     * @param capacity New power-of-two slot count.
     */
    void rehash(const std::size_t capacity)
    {
        std::vector<Slot> replacement(capacity);
        if (!slots_.empty()) {
            const std::size_t mask = capacity - 1U;
            for (Slot& slot : slots_) {
                if (slot.stamp != epoch_) {
                    continue;
                }
                std::size_t index = hash_(slot.key) & mask;
                while (replacement[index].stamp == epoch_) {
                    index = (index + 1U) & mask;
                }
                replacement[index] = std::move(slot);
            }
        }
        slots_ = std::move(replacement);
    }

  private:
    std::vector<Slot> slots_{};
    Hash              hash_{};
    std::uint64_t     epoch_{ 1U };
    std::size_t       live_{ 0U };
    mutable std::uint64_t probes_{ 0U };
};

} // namespace detail

VN_BACKEND_VK_NS_END

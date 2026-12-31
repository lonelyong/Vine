#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <vine/graphics/graphics_global.hpp>

VN_GRAPHICS_NS_BEGIN

namespace detail
{

/**
 * @brief A compact open-addressed key/value index with tombstone erasure for internal content-side lookups.
 *
 * @details
 * - WHY IT EXISTS (`G10`): the scene publisher answers node-id -> row and buffer-address -> watch probes on the
 *   content thread. A node-based `std::unordered_map` allocates one heap node per row / watched buffer, which at
 *   500k entries is exactly the per-row allocation tax the compact row table avoids. This table keeps one flat
 *   slot vector and rehashes by moving slots.
 * - POWER-OF-TWO CAPACITY, linear probing, 70% maximum occupancy (tombstones included). Erasure marks a tombstone;
 *   the next insert at the threshold rehashes (doubling or same-size to drop tombstones). The probe stops at an
 *   empty slot, so the occupancy invariant guarantees termination.
 * - KEY/VALUE ARE TRIVIAL VALUE TYPES owned by copy; the table never owns objects they name. References returned by
 *   `find` / `insertOrAssign` are valid until the next insert, erase, or clear.
 *
 * @tparam Key  Key value compared with `operator==`; default-constructible.
 * @tparam Value Stored value; default-constructible.
 * @tparam Hash Callable `std::size_t(const Key&) noexcept`.
 */
template <class Key, class Value, class Hash>
class FlatIndex final
{
  public:
    static constexpr std::size_t kInitialCapacity = 16U;

    /**
     * @brief Finds @p key.
     *
     * @param key Key to look up.
     * @return The stored value, or null when absent.
     */
    Value* find(const Key& key) noexcept
    {
        if (slots_.empty()) {
            return nullptr;
        }
        Slot* const slot = locateMutable(key);
        return slot != nullptr && slot->state == kOccupied ? &slot->value : nullptr;
    }

    /**
     * @brief Finds @p key for a read-only caller.
     *
     * @param key Key to look up.
     * @return The stored value, or null when absent.
     */
    const Value* find(const Key& key) const noexcept
    {
        if (slots_.empty()) {
            return nullptr;
        }
        const Slot* const slot = locate(key);
        return slot != nullptr && slot->state == kOccupied ? &slot->value : nullptr;
    }

    /**
     * @brief Inserts @p key or replaces its value.
     *
     * @param key   Key to place.
     * @param value Value to store.
     * @return The stored value reference, valid until the next table mutation.
     */
    Value& insertOrAssign(const Key& key, Value value)
    {
        if (slots_.empty()) {
            rehash(kInitialCapacity);
        }
        if ((count_ + tombstones_ + 1U) * 10U >= slots_.size() * 7U) {
            const bool grow = (count_ + 1U) * 10U >= slots_.size() * 4U;
            rehash(slots_.size() * (grow ? 2U : 1U));
        }
        const std::size_t mask = slots_.size() - 1U;
        std::size_t       index = hashKey(key) & mask;
        std::size_t       first_tombstone = kInvalid;
        for (;;) {
            Slot& slot = slots_[index];
            if (slot.state == kOccupied && slot.key == key) {
                slot.value = std::move(value);
                return slot.value;
            }
            if (slot.state == kTombstone && first_tombstone == kInvalid) {
                first_tombstone = index;
            }
            if (slot.state == kEmpty) {
                const std::size_t target = first_tombstone != kInvalid ? first_tombstone : index;
                Slot&             chosen = slots_[target];
                if (chosen.state == kTombstone) {
                    --tombstones_;
                }
                chosen.key   = key;
                chosen.value = std::move(value);
                chosen.state = kOccupied;
                ++count_;
                return chosen.value;
            }
            index = (index + 1U) & mask;
        }
    }

    /**
     * @brief Erases @p key when present.
     *
     * @param key Key to erase.
     * @return true when a row was removed.
     */
    bool erase(const Key& key) noexcept
    {
        if (slots_.empty()) {
            return false;
        }
        Slot* const slot = locateMutable(key);
        if (slot == nullptr || slot->state != kOccupied) {
            return false;
        }
        slot->key   = Key{};
        slot->value = Value{};
        slot->state = kTombstone;
        --count_;
        ++tombstones_;
        return true;
    }

    /**
     * @brief Erases every row for which @p predicate answers true.
     *
     * @tparam Predicate Callable `bool(const Key&, const Value&)`; must not mutate the table.
     * @param predicate Predicate over occupied rows.
     * @return How many rows were erased.
     */
    template <class Predicate>
    std::size_t eraseIf(Predicate&& predicate)
    {
        std::size_t removed = 0U;
        for (Slot& slot : slots_) {
            if (slot.state != kOccupied || !predicate(slot.key, slot.value)) {
                continue;
            }
            slot.key   = Key{};
            slot.value = Value{};
            slot.state = kTombstone;
            --count_;
            ++tombstones_;
            ++removed;
        }
        return removed;
    }

    /** @brief Removes every row while keeping the slot vector's capacity. */
    void clear() noexcept
    {
        for (Slot& slot : slots_) {
            slot.key   = Key{};
            slot.value = Value{};
            slot.state = kEmpty;
        }
        count_      = 0U;
        tombstones_ = 0U;
    }

    /**
     * @brief Ensures the table can hold @p expected rows without rehashing.
     *
     * @param expected Expected row count.
     */
    void reserve(const std::size_t expected)
    {
        if (expected == 0U) {
            return;
        }
        const std::size_t needed = (expected * 10U + 6U) / 7U;
        std::size_t       capacity = slots_.size() < kInitialCapacity ? kInitialCapacity : slots_.size();
        while (capacity < needed) {
            capacity *= 2U;
        }
        if (capacity > slots_.size()) {
            rehash(capacity);
        }
    }

    /** @brief Gets how many rows are present. */
    std::size_t size() const noexcept
    {
        return count_;
    }

    /** @brief Answers whether no row is present. */
    bool empty() const noexcept
    {
        return count_ == 0U;
    }

    /**
     * @brief Visits every present row.
     *
     * @tparam Fn Callable `void(const Key&, Value&)`.
     * @param fn Visitor; must not mutate the table's keys or erase/insert rows through it.
     */
    template <class Fn>
    void forEach(Fn&& fn)
    {
        for (Slot& slot : slots_) {
            if (slot.state == kOccupied) {
                fn(slot.key, slot.value);
            }
        }
    }

    /**
     * @brief Visits every present row for a read-only caller.
     *
     * @tparam Fn Callable `void(const Key&, const Value&)`.
     * @param fn Visitor.
     */
    template <class Fn>
    void forEach(Fn&& fn) const
    {
        for (const Slot& slot : slots_) {
            if (slot.state == kOccupied) {
                fn(slot.key, slot.value);
            }
        }
    }

  private:
    static constexpr std::uint8_t kEmpty     = 0U;
    static constexpr std::uint8_t kOccupied  = 1U;
    static constexpr std::uint8_t kTombstone = 2U;
    static constexpr std::size_t  kInvalid   = static_cast<std::size_t>(-1);

    struct Slot {
        Key          key{};
        Value        value{};
        std::uint8_t state{ kEmpty };
    };

    static std::size_t mixHash(std::size_t value) noexcept
    {
        value ^= value >> 30U;
        value *= 0xbf58476d1ce4e5b9ULL;
        value ^= value >> 27U;
        value *= 0x94d049bb133111ebULL;
        value ^= value >> 31U;
        return value;
    }

    std::size_t hashKey(const Key& key) const noexcept
    {
        return mixHash(static_cast<std::size_t>(Hash{}(key)));
    }

    const Slot* locate(const Key& key) const noexcept
    {
        const std::size_t mask  = slots_.size() - 1U;
        std::size_t       index = hashKey(key) & mask;
        for (;;) {
            const Slot& slot = slots_[index];
            if (slot.state == kEmpty) {
                return &slot;
            }
            if (slot.state == kOccupied && slot.key == key) {
                return &slot;
            }
            index = (index + 1U) & mask;
        }
    }

    Slot* locateMutable(const Key& key) noexcept
    {
        const std::size_t mask  = slots_.size() - 1U;
        std::size_t       index = hashKey(key) & mask;
        for (;;) {
            Slot& slot = slots_[index];
            if (slot.state == kEmpty) {
                return &slot;
            }
            if (slot.state == kOccupied && slot.key == key) {
                return &slot;
            }
            index = (index + 1U) & mask;
        }
    }

    void rehash(const std::size_t capacity)
    {
        std::vector<Slot> replacement(capacity > kInitialCapacity ? capacity : kInitialCapacity);
        const std::size_t mask = replacement.size() - 1U;
        for (Slot& slot : slots_) {
            if (slot.state != kOccupied) {
                continue;
            }
            std::size_t index = hashKey(slot.key) & mask;
            while (replacement[index].state == kOccupied) {
                index = (index + 1U) & mask;
            }
            replacement[index] = std::move(slot);
        }
        slots_      = std::move(replacement);
        tombstones_ = 0U;
    }

  private:
    std::vector<Slot> slots_{};
    std::size_t       count_{ 0U };
    std::size_t       tombstones_{ 0U };
};

} // namespace detail

VN_GRAPHICS_NS_END

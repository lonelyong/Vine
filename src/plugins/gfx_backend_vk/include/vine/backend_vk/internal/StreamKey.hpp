#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>

#include <vine/Buffer.hpp>
#include <vine/intrusive_ptr.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The identity of ONE uploaded copy of a buffer's bytes: WHICH `Buffer`, at WHICH revision.
 *
 * @details
 * - WHY IT IS NOT THE SLICE (`G1`). The bytes a device copies are the BUFFER's; a slice is a READER's view of them (a
 *   channel's `offset`/`components`, a primitive's `first`/`count`). Keying the upload by the slice would keep one
 *   upload per channel - an arena ("one buffer, one segment per geometry") would upload the same bytes once per
 *   segment, and two segments of one revision would need two bind spellings. So the key names the bytes and the
 *   reader keeps the offsets: this type has no field a reader could disagree about.
 * - WHY `(source, revision)` IS SOUND. The entry that holds this key also HOLDS the `Buffer` (`N11`,
 *   `ADR-2026-11-09-address-keys-hold-the-object`), so the address cannot be recycled while the entry exists, and the
 *   revision belongs to the very object the bytes came from. A `Buffer` starts at revision 0, so a fresh object at a
 *   released address can never read as an older object's bytes: the older entry still occupies the address, and a new
 *   revision is a new key by construction (`Buffer::setRevision`).
 * - ONE FACT, ONE SPELLING. `streamKeyOf` is how a key is made and `==` is what compares two; an entry answers its own
 *   key through the same function, so "the same bytes" and "the same key" cannot drift apart.
 *
 * @note The element type is NOT part of the key and cannot be: a `float` buffer is read as vertex/instance data and a
 *       `std::uint32_t` one as indices, so the two can never key the same bytes (see `streamUsageOf` for the one place
 *       the element type decides anything).
 */
struct StreamKey {
    /// The `Buffer` object the bytes belong to (its address; the entry that holds the key holds the object).
    const void* source{ nullptr };
    /// The `Buffer::revision()` the bytes were copied at.
    std::uint64_t revision{ 0 };

    /** @brief Compares the two facts that make the key (the address and the revision, nothing else). */
    friend bool operator==(const StreamKey&, const StreamKey&) = default;
};

/**
 * @brief The hash a table keyed by `StreamKey` needs (address and revision mixed once).
 */
struct StreamKeyHash {
    /**
     * @brief Hashes @p key.
     *
     * @param key The identity to hash.
     * @return A stable hash of (address, revision).
     */
    [[nodiscard]] std::size_t operator()(const StreamKey& key) const noexcept
    {
        // THE ADDRESS IS ALREADY WELL SPREAD; the revision is folded in with the odd golden-ratio constant, so a byte
        // edit changes the bucket instead of extending one chain.
        const std::size_t address = std::hash<const void*>{}(key.source);
        return address ^ (static_cast<std::size_t>(key.revision) * static_cast<std::size_t>(0x9e3779b97f4a7c15ULL));
    }
};

/**
 * @brief Gets the identity of the bytes @p buffer holds right now.
 *
 * @details
 * - A NULL @p buffer NAMES NOTHING (an empty channel, a segment whose buffer was dropped): the answer is a default key,
 *   which no entry is ever filed under because a stream is only built from bytes that exist.
 * - THE REVISION IS READ HERE, so the caller that uploads afterwards records AT LEAST the revision it keyed on: a
 *   writer landing in between costs one extra upload, never stale bytes filed under a newer number.
 * - THE POINTER IS BORROWED (a `Buffer` is reached through `intrusive_ptr`; the key only names it), and it is a
 *   `Buffer<T> const*` so one definition serves a mutable and a read-only holder - the identity does not care which.
 *
 * @param buffer The buffer whose bytes are read (borrowed; null names nothing).
 * @return The identity of those bytes (see the type's note).
 */
template <typename T>
[[nodiscard]] StreamKey streamKeyOf(const vn::Buffer<T>* buffer) noexcept
{
    return buffer == nullptr ? StreamKey{} : StreamKey{ buffer, buffer->revision() };
}

VN_BACKEND_VK_NS_END

#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <volk.h>

#include <vine/backend_vk/internal/MemoryAllocator.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The backend's ONE buffer factory and its ONE destroyer: every `VkBuffer` this plugin creates is made here.
 *
 * @details
 * - WHY FREE FUNCTIONS OVER BORROWED STATE: streams (cache side), the uniform ring (scratch side) and a readback all
 *   upload into the device's memory pool the same way, and neither side owns the pool - so the verbs take the device,
 *   the table and the allocator instead of belonging to a class that would then own somebody else's state.
 * - WHY ITS OWN HEADER (review 33 W1): the factory is about BUFFERS, not about content. `ReadbackStaging` needs it and
 *   needs none of `ContentAbi.hpp`'s content vocabulary, and a unit kept low-level enough for a tool to use beside the
 *   plugin (C10) should not include the content ABI's header to create one buffer.
 * - THIS IS THE FRAMEWORK'S BUFFER RULE, STATED ONCE: streams, staging buffers, the uniform ring and a readback all
 *   come through here, so a rule about creation cannot be forgotten by one of them. It used to be spelled three times
 *   - a factory, a verbatim copy in `ContentImages`, and an inline sequence in `ReadbackStaging` - which is how the
 *   size ceilings below could have been added to one path and not the others.
 *   `scripts/check_vk_buffer_creation.py` (ctest `vk_buffer_creation`) fails the day a `VkBufferCreateInfo` appears
 *   anywhere else under `src/`.
 *
 * @note This is an internal header: it names Vulkan types, which the plugin's shell headers do not (see
 *       `scripts/check_vk_exposure.py`).
 */
namespace detail {

/**
 * @brief Creates a buffer and binds a slice of @p allocator of the memory TYPE @p purpose asks for: THE ONE PLACE
 *        A `VkBuffer` IS CREATED in this backend.
 *
 * @details
 * - THE SIZE IS ASKED BEFORE THE DRIVER (see MemoryAllocator::acceptsBufferSize): a size above the device's
 *   `maxBufferSize` and a size of zero are both INVALID `vkCreateBuffer` calls (`VUID-VkBufferCreateInfo-size-06409`
 *   / `-00912`), not failed ones, so the pool refuses them first - and reports the refusal through its one sink, where
 *   it carries the ceiling, so a host can tell "shrink it" from "the device is full".
 * - THE MEMORY TYPE IS THE CALLER'S PURPOSE (see MemoryPurpose): `HostVisible` for a staging buffer or host-written
 *   ring, `Stream` for vertex/index bytes (device-local, host-writable where the device offers one type that is both).
 *   A host-visible block's mapping is PERSISTENT (see MemoryAllocator::map): coherent memory needs no flush, so a
 *   caller writes through the address the pool answers instead of mapping and unmapping around one memcpy.
 * - A failure leaves nothing behind: the buffer is destroyed before this answers false.
 *
 * @param table        The device's entry points.
 * @param device       The logical device.
 * @param allocator    The memory pool the slice comes from.
 * @param size         Bytes to allocate; must be > 0 (a zero is refused here, not by the driver).
 * @param usage        Buffer usage flags.
 * @param purpose      What the buffer is FOR (decides the memory type; see MemoryPurpose).
 * @param buffer       Receives the buffer.
 * @param memory       Receives the pool range the buffer is bound into.
 * @param refusal      Receives the pool's answer for EITHER pool step: the creation ceiling / zero-size rule
 *                     (`BeyondBufferLimit` / `InvalidRequest`) or the allocation that follows (`NoType`,
 *                     `BeyondAllocationLimit`, `OutOfMemory`, ...). Stays `Ok` when a driver call failed instead
 *                     (`vkCreateBuffer` / `vkBindBufferMemory`), which is the caller's cue to classify that as a
 *                     plain failure.
 * @return true when both exist.
 */
[[nodiscard]] inline bool createBuffer(const VolkDeviceTable& table,
                                       const VkDevice         device,
                                       MemoryAllocator&       allocator,
                                       const VkDeviceSize     size,
                                       const VkBufferUsageFlags usage,
                                       const MemoryPurpose    purpose,
                                       VkBuffer&              buffer,
                                       MemorySlice&           memory,
                                       MemoryRefusal*         refusal = nullptr)
{
    buffer = VK_NULL_HANDLE;
    memory = MemorySlice{};
    if (!allocator.acceptsBufferSize(size, purpose, refusal)) {
        return false;
    }
    VkBufferCreateInfo info{};
    info.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size        = size;
    info.usage       = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (table.vkCreateBuffer(device, &info, nullptr, &buffer) != VK_SUCCESS) {
        buffer = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryRequirements requirements{};
    table.vkGetBufferMemoryRequirements(device, buffer, &requirements);

    memory = allocator.allocate(requirements, purpose, MemoryTiling::Linear, refusal);
    if (!memory.valid()) {
        table.vkDestroyBuffer(device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
        return false;
    }
    if (table.vkBindBufferMemory(device, buffer, memory.memory, memory.offset) != VK_SUCCESS) {
        allocator.release(memory);
        table.vkDestroyBuffer(device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

/**
 * @brief Creates a buffer in HOST-VISIBLE coherent memory (a staging buffer, the uniform ring, a readback): the
 *        `HostVisible` spelling of @ref createBuffer.
 *
 * @param table     The device's entry points.
 * @param device    The logical device.
 * @param allocator The memory pool the slice comes from.
 * @param size      Bytes to allocate; must be > 0.
 * @param usage     Buffer usage flags.
 * @param buffer    Receives the buffer.
 * @param memory    Receives the pool range the buffer is bound into.
 * @param refusal   Receives the pool's answer when IT refused (see @ref createBuffer).
 * @return true when both exist.
 */
[[nodiscard]] inline bool createHostBuffer(const VolkDeviceTable& table,
                                           const VkDevice         device,
                                           MemoryAllocator&       allocator,
                                           const VkDeviceSize     size,
                                           const VkBufferUsageFlags usage,
                                           VkBuffer&              buffer,
                                           MemorySlice&           memory,
                                           MemoryRefusal*         refusal = nullptr)
{
    return createBuffer(table, device, allocator, size, usage, MemoryPurpose::HostVisible, buffer, memory, refusal);
}

/**
 * @brief Destroys a buffer and gives its slice back to the pool (idempotent).
 *
 * @note IMMEDIATE, ON PURPOSE: this is the TEARDOWN and REPLACEMENT path, both of which run while nothing that could
 *       name the buffer is in flight (a teardown follows the device's own idle; a replacement happens while the
 *       current frame is still being recorded, before it is submitted). A *released* entry goes through the owner's
 *       `releaseLater` instead - and when frames overlap across sessions, a replacement must go the same way (see
 *       `.ai/design/graphics-sessions.md`, S6).
 *
 * @param table     The device's entry points.
 * @param device    The logical device.
 * @param allocator The memory pool the slice came from.
 * @param buffer    Buffer to destroy.
 * @param memory    The slice to release.
 */
inline void destroyBuffer(const VolkDeviceTable& table,
                          const VkDevice         device,
                          MemoryAllocator&       allocator,
                          VkBuffer&              buffer,
                          MemorySlice&           memory) noexcept
{
    if (buffer != VK_NULL_HANDLE) {
        table.vkDestroyBuffer(device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
    }
    allocator.release(memory);
}

} // namespace detail

VN_BACKEND_VK_NS_END

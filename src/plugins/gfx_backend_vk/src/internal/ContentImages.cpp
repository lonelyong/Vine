#include <vine/backend_vk/internal/ContentImages.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

/**
 * @brief Gets the Vulkan format a texture's pixel layout uploads as.
 *
 * @details
 * - The sRGB spellings stay sRGB: the sampler decodes to linear on every read, which is the engine's colour-space
 *   contract (see PixelFormat). Declaring an sRGB image UNORM would sample it a gamma too bright.
 * - Depth formats have no sampled-colour use here, so they answer `VK_FORMAT_UNDEFINED`: a depth image is a pass
 *   input (an `ImageRef`), never a material texture.
 *
 * @param format The texture's pixel format.
 * @return The Vulkan format, or `VK_FORMAT_UNDEFINED`.
 */
VkFormat formatOf(vn::imaging::PixelFormat format) noexcept
{
    using vn::imaging::PixelFormat;
    switch (format) {
    case PixelFormat::R8Unorm: return VK_FORMAT_R8_UNORM;
    case PixelFormat::R8Srgb: return VK_FORMAT_R8_SRGB;
    case PixelFormat::Rg8Unorm: return VK_FORMAT_R8G8_UNORM;
    case PixelFormat::Rgb8Unorm: return VK_FORMAT_R8G8B8_UNORM;
    case PixelFormat::Rgb8Srgb: return VK_FORMAT_R8G8B8_SRGB;
    case PixelFormat::Rgba8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case PixelFormat::Rgba8Srgb: return VK_FORMAT_R8G8B8A8_SRGB;
    case PixelFormat::Bgra8Unorm: return VK_FORMAT_B8G8R8A8_UNORM;
    case PixelFormat::Bgra8Srgb: return VK_FORMAT_B8G8R8A8_SRGB;
    case PixelFormat::R16Float: return VK_FORMAT_R16_SFLOAT;
    case PixelFormat::Rg16Float: return VK_FORMAT_R16G16_SFLOAT;
    case PixelFormat::Rgba16Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case PixelFormat::R32Float: return VK_FORMAT_R32_SFLOAT;
    case PixelFormat::Rg32Float: return VK_FORMAT_R32G32_SFLOAT;
    case PixelFormat::Rgba32Float: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case PixelFormat::D16Unorm:
    case PixelFormat::D24UnormS8Uint:
    case PixelFormat::D32Float:
    case PixelFormat::Unknown: return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

/** @brief The Vulkan filter for an SDK filter. */
VkFilter filterOf(vn::graphics::Sampler::Filter filter) noexcept
{
    return filter == vn::graphics::Sampler::Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

/** @brief The Vulkan mip mode for an SDK mip mode. */
VkSamplerMipmapMode mipmapModeOf(vn::graphics::Sampler::MipmapMode mode) noexcept
{
    return mode == vn::graphics::Sampler::MipmapMode::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

/** @brief The Vulkan address mode for an SDK address mode. */
VkSamplerAddressMode addressModeOf(vn::graphics::Sampler::AddressMode mode) noexcept
{
    using AddressMode = vn::graphics::Sampler::AddressMode;
    switch (mode) {
    case AddressMode::Repeat: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::ClampToBorder: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case AddressMode::MirrorClampToEdge: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

/** @brief The Vulkan border colour for an SDK border colour. */
VkBorderColor borderColorOf(vn::graphics::Sampler::BorderColor color) noexcept
{
    using BorderColor = vn::graphics::Sampler::BorderColor;
    switch (color) {
    case BorderColor::TransparentBlack: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    case BorderColor::OpaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    case BorderColor::OpaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
    return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}

/**
 * @brief Rounds @p offset up to a `VkBufferImageCopy` source offset boundary for @p alignment bytes per texel.
 *
 * @details
 * - `VkBufferImageCopy::bufferOffset` must be a multiple of the format's texel block size
 *   (VUID-vkCmdCopyBufferToImage-dstImage-07975). For the uncompressed colour formats this backend uploads that is
 *   `bytesPerPixel`: 1, 2, 3, 4, 8 or 16 - not a universal four-byte boundary. An `Rgb8` texel block is three bytes
 *   and an `Rgba16Float` block is eight, so centring every level on four would put the next region at an offset the
 *   driver is entitled to refuse.
 * - It is a free function because it is a fact about the COPY, not about one upload: both the sizing walk and the
 *   writing walk of `prepareUpload` have to round the same way, or the buffer would be sized for one layout and filled
 *   by another.
 *
 * @param offset    The byte offset to round.
 * @param alignment The format's texel block size in bytes (1 or less rounds nothing).
 * @return The smallest multiple of @p alignment that is not below @p offset.
 */
constexpr VkDeviceSize alignedCopyOffset(const VkDeviceSize offset, const VkDeviceSize alignment) noexcept
{
    if (alignment <= 1U) {
        return offset;
    }
    return ((offset + alignment - 1U) / alignment) * alignment;
}

/**
 * @brief The hash the sampler cache needs: every field `Sampler::operator==` reads, mixed once.
 *
 * @details
 * - EQUAL VALUES MUST HASH EQUALLY, and `Sampler::operator==` compares floats by value: `-0.0F == +0.0F`, so the
 *   zero is normalized before its bits are read. The cache refuses non-finite values before insertion, so the finite
 *   bit patterns are the only keys it stores; a NaN lookup still misses because equality is false.
 * - THE CACHE IS A HASH TABLE, NOT A LINEAR SCAN (review 55): the device's `maxSamplerAllocationCount` floor is 4000,
 *   and `samplerFor` runs for every textured slot and for the shadow sampler at every frame head, so a linear walk
 *   made the per-draw cost grow with the session's distinct sampler states.
 */
struct SamplerHash {
    /**
     * @brief Hashes @p sampler over exactly the fields its equality reads.
     *
     * @param sampler The read state to hash.
     * @return A stable hash of the state.
     */
    std::size_t operator()(const vn::graphics::Sampler& sampler) const noexcept
    {
        std::size_t hash = 0;
        const auto  mix  = [&hash](const std::uint64_t value) noexcept {
            hash ^= static_cast<std::size_t>(value) + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
        };
        const auto bits = [](const float value) noexcept {
            const float normalized = value == 0.0F ? 0.0F : value;
            std::uint32_t out      = 0U;
            std::memcpy(&out, &normalized, sizeof(out));
            return out;
        };
        mix(static_cast<std::uint64_t>(sampler.min_filter));
        mix(static_cast<std::uint64_t>(sampler.mag_filter));
        mix(static_cast<std::uint64_t>(sampler.mipmap_mode));
        mix(static_cast<std::uint64_t>(sampler.address_u));
        mix(static_cast<std::uint64_t>(sampler.address_v));
        mix(static_cast<std::uint64_t>(sampler.address_w));
        mix(static_cast<std::uint64_t>(sampler.border_color));
        mix(bits(sampler.anisotropy));
        mix(bits(sampler.lod_bias));
        mix(bits(sampler.min_lod));
        mix(bits(sampler.max_lod));
        return hash;
    }
};

} // namespace

struct ContentImages::Impl {
    /**
     * @brief One uploaded texture revision.
     *
     * THE ENTRY IS THE SHAREABLE UNIT (see ContentParkFn): the table owns one, and every frame that resolved its view holds
     * one too - so a release can erase the table's share while a recording frame keeps reading the image, and the park
     * destroys them when neither is left and the submission watermark has passed.
     * IT NAMES THE TEXTURE, IT DOES NOT HOLD IT (see the class note): `source` answers "did this texture end", and
     * `key` says which identity this upload IS (`(texture id, revision)`, see `Texture::ref()`) - so the row is found by
     * the identity it was built for, never by an address the allocator may have handed to a later texture.
     */
    struct Entry {
        vn::wptr<const vn::graphics::Texture> source;
        vn::graphics::ContentRef         key{};
        std::uint64_t                    bytes{ 0 }; // Bytes this image was uploaded from (its residency weight).
        VkImage                          image{ VK_NULL_HANDLE };
        MemorySlice                      memory{}; // The pool range the image is bound into.
        VkImageView                      view{ VK_NULL_HANDLE };
    };

    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    /// The physical device whose format features gate a texture's format (borrowed; outlives this cache).
    VkPhysicalDevice       physical{ VK_NULL_HANDLE };
    /// The device's memory pool (borrowed: the device owns it and outlives this cache).
    MemoryAllocator* allocator{ nullptr };

    /// The device's park seam (see ContentParkFn). Empty destroys immediately (before initialize, during teardown).
    ContentParkFn park{};

    /// The largest anisotropy factor the device honours (see setMaxAnisotropy): a sampler built above it would be an
    /// invalid create, so the request is clamped here - the same number the capabilities report.
    float max_anisotropy{ 1.0F };

    /// The largest |mipLodBias| the device accepts (see setMaxSamplerLodBias); the request is clamped to ±it, the same
    /// number `Capabilities::limits.max_sampler_lod_bias` states.
    float max_sampler_lod_bias{ 2.0F };

    /// How many samplers the device allows at once (see setMaxSamplerCount): creating the (N+1)th is undefined
    /// behaviour per the spec's note on `maxSamplerAllocationCount`, so the cache refuses it. 0 = unstated.
    std::uint32_t max_sampler_count{ 0 };

    /// The largest texture side the device creates (see setMaxTextureExtent); 0 = unstated, which refuses nothing.
    std::uint32_t max_texture_extent{ 0 };

    /// Whether the device enabled `samplerMirrorClampToEdge` (see setSamplerMirrorClampToEdge): the address mode is
    /// spec-invalid without it (VUID-VkSamplerCreateInfo-addressModeU-01079), so a sampler asking for it is refused.
    bool sampler_mirror_clamp_to_edge{ false };

    std::unordered_map<vn::graphics::ContentRef, std::shared_ptr<Entry>> textures;
    /// Resident rows by texture id (review 56): the table holds one revision per texture, so the id maps to its current
    /// key and promotion/release find the row they replace without scanning every resident texture.
    std::unordered_map<vn::graphics::Handle, vn::graphics::ContentRef> resident_by_id;

    /**
     * @brief One driver's upload bookkeeping (see BatchId): what it recorded and has not proven, and what it replaced.
     *
     * @details
     * - `pending` IS THE PUBLICATION LEDGER (see the class note): an entry lives here from "its copy was recorded" until
     *   "the batch's fence was waited", and only @ref batchCompleted moves it into `textures`. A frame head that asks
     *   for the texture meanwhile finds it here for its OWN batch only, so another driver copies it for itself instead
     *   of binding an image nobody filled.
     * - `retired` holds what a promotion replaced (and what a host release removed while it was pending): parked
     *   against the device's watermark, because a submitted frame of another driver may still sample them.
     * - BATCHED BY DRIVER, because "the command buffer that recorded this copy has completed" is a fact about ONE
     *   driver's submission. With two frames in flight, the frame that ends first must not free the staging of the
     *   frame that is still recording.
     */
    struct Batch {
        /// Pending copies keyed by texture identity: a frame that samples one texture twice finds its own copy in
        /// O(1) instead of walking every upload the batch recorded (review 55).
        std::unordered_map<vn::graphics::ContentRef, std::shared_ptr<Entry>> pending;
        std::vector<std::shared_ptr<Entry>>           retired;
        std::vector<std::pair<VkBuffer, MemorySlice>> staging;
        /// THIS driver's stand-ins while their copies are unproven, indexed by StandInKind. A second driver that needs
        /// one while the first is still recording gets its own entry and copy instead of binding an image whose copy
        /// only exists in another command buffer (see ensureStandIn / batchCompleted).
        std::array<std::shared_ptr<Entry>, 2U> stand_ins{};
    };
    std::unordered_map<ContentBatchId, Batch> batches;
    /// The next batch id (see openBatch): starts at 1 and is never reused, so no batch is 0 ("nobody").
    ContentBatchId next_batch_{ 1 };

    /**
     * @brief What the PREPARE phase built for one upload: one host-visible buffer holding every layer and mip, the image
     *        range it fills, and the copy regions that read it.
     *
     * @details
     * - ONE BUFFER PER UPLOAD, NOT ONE PER LAYER: the whole upload is one allocation, one mapping and one
     *   `vkCmdCopyBufferToImage` (that call takes the whole region array), so a cube map's six faces cost one object
     *   instead of six - and a failure has one thing to give back rather than the layers built so far (see §2.23).
     * - THE REGIONS ARE BUILT HERE, ONCE: the recording phase states them to the driver and allocates nothing, which is
     *   what lets it answer no failure at all (see the class note: "prepared, then recorded").
     */
    struct StagedUpload {
        VkBuffer                       buffer{ VK_NULL_HANDLE }; ///< The staging buffer (handed to the batch on record).
        MemorySlice                    memory{};                 ///< The pool range that buffer is bound into.
        VkImageSubresourceRange        range{};                  ///< Every layer and mip the upload fills.
        std::vector<VkBufferImageCopy> regions;                  ///< One per layer and mip, in buffer order.
        std::uint64_t                  bytes{ 0 };               ///< Bytes copied in (the entry's residency weight).
    };

    std::unordered_map<vn::graphics::Sampler, VkSampler, SamplerHash> samplers;

    /// Which of the two 1x1 stand-ins an entry is (see StandIn).
    enum class StandInKind : std::size_t
    {
        D2   = 0U,
        Cube = 1U,
    };

    /// One PUBLISHED 1x1 stand-in: its copy's batch has completed, so every later frame may bind it (see Batch::stand_ins
    /// for the unproven copies a frame owns in the meantime).
    struct StandIn
    {
        std::shared_ptr<Entry> entry{};
    };

    /// THE TWO STAND-INS: a 2D one every absent 2D slot binds, and a cube one matching `samplerCube` when its
    /// BaseColor slot is absent; a 2D view bound to a cube sampler is a descriptor mismatch even when the slot's
    /// presence bit is clear. Each is an ENTRY like any other, so a frame keeps the view it bound (see TextureView).
    std::array<StandIn, 2U> stand_ins{};
    VkSampler               stand_in_sampler{ VK_NULL_HANDLE };

    /// The numbers a report reads (see Progress): cumulative builds/copies/releases, plus the status counts.
    std::uint64_t built{ 0 };
    std::uint64_t uploaded_bytes{ 0 };
    std::uint64_t released{ 0 };
    std::uint64_t bytes_total{ 0 };
    /// Pending copies maintained where the batch books change (review 56), so `progress()` is O(1) instead of walking
    /// every batch's pending map on each of a frame's content-number reads.
    std::uint32_t pending_count_{ 0 };
    std::uint64_t pending_bytes_{ 0 };
    /// Cache-lookup witnesses (see Progress): how often the frame head asked for the stand-ins / a sampler.
    std::uint64_t stand_in_requests{ 0 };
    std::uint64_t sampler_lookups{ 0 };

    /** @brief Records one pending copy's bytes in the incremental pending totals. */
    void addPending(const std::uint64_t bytes) noexcept
    {
        ++pending_count_;
        pending_bytes_ += bytes;
    }

    /** @brief Removes one pending copy's bytes from the incremental pending totals. */
    void removePending(const std::uint64_t bytes) noexcept
    {
        if (pending_count_ > 0U) {
            --pending_count_;
        }
        pending_bytes_ = bytes <= pending_bytes_ ? pending_bytes_ - bytes : 0U;
    }

    /**
     * @brief Creates a buffer through the ONE factory (see detail::createHostBuffer): the size ceilings, the binding
     *        rule and the report are the factory's, not this cache's.
     *
     * @param size   Bytes to allocate (must be > 0).
     * @param usage  Buffer usage flags.
     * @param buffer Receives the buffer.
     * @param memory Receives the pool range the buffer is bound into.
     * @return true when both exist.
     */
    [[nodiscard]] bool createHostBuffer(const VkDeviceSize size,
                                        const VkBufferUsageFlags usage,
                                        VkBuffer&                buffer,
                                        MemorySlice&             memory) const
    {
        return detail::createHostBuffer(*table, device, *allocator, size, usage, buffer, memory);
    }

    /** @brief Destroys a buffer and gives its slice back to the pool (idempotent). */
    void destroyBuffer(VkBuffer& buffer, MemorySlice& memory) const noexcept
    {
        if (buffer != VK_NULL_HANDLE) {
            table->vkDestroyBuffer(device, buffer, nullptr);
            buffer = VK_NULL_HANDLE;
        }
        if (allocator != nullptr) {
            allocator->release(memory);
        }
    }

    /**
     * @brief Runs @p destroy now, or parks it with the device until no submitted frame - and no frame still recording -
     *        can still name the entry.
     *
     * @details
     * - The same rule the content cache states (see ContentCaches::setRetirement): the cache answers "is this image
     *   resident", the queue answers "may this object be destroyed", and without a queue - before initialize, or during
     *   a teardown that already idled the device - the destruction runs at once.
     *
     * @param named   The entry whose objects @p destroy will release (the park's share probe; empty = nobody else can
     *                hold it).
     * @param destroy What to run when the image may go (it keeps the entry alive until then).
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
    {
        if (park) {
            park(std::move(named), std::move(destroy));
            return;
        }
        destroy();
    }

    /** @brief Destroys one uploaded image entry (idempotent). */
    void destroyEntry(Entry& entry) const noexcept
    {
        if (entry.view != VK_NULL_HANDLE) {
            table->vkDestroyImageView(device, entry.view, nullptr);
            entry.view = VK_NULL_HANDLE;
        }
        if (entry.image != VK_NULL_HANDLE) {
            table->vkDestroyImage(device, entry.image, nullptr);
            entry.image = VK_NULL_HANDLE;
        }
        if (allocator != nullptr) {
            allocator->release(entry.memory);
        }
    }

    /**
     * @brief Parks one uploaded image entry so a frame that still names it keeps it valid.
     *
     * @details
     * - THE ONE PLACE AN ENTRY IS HANDED TO THE PARK SEAM: a host release, a sweep, a completed replacement
     *   and an abandoned batch all say "this entry is nobody's to keep any more", so all four go through here
     *   and the entry's own share travels with the parked act.
     *
     * @param entry The entry to destroy once no frame can still name it (ignored when null).
     */
    void parkEntry(std::shared_ptr<Entry> entry)
    {
        if (entry == nullptr) {
            return;
        }
        const std::weak_ptr<const void> named = entry;
        releaseLater(named, [target = this, entry = std::move(entry)]() { target->destroyEntry(*entry); });
    }

    /**
     * @brief Parks one staging buffer (no entry owns it, so the park probe is empty).
     *
     * @param buffer The buffer to destroy.
     * @param memory The pool range it is bound into.
     */
    void parkBuffer(VkBuffer buffer, MemorySlice memory)
    {
        releaseLater(std::weak_ptr<const void>{},
                     [target = this, buffer, memory]() mutable { target->destroyBuffer(buffer, memory); });
    }

    /**
     * @brief Creates an image, binds it to device-local memory and creates the view the sampler reads.
     *
     * @details
     * - THE ONE IMAGE-CREATION BODY for a texture revision and both 1x1 stand-ins: the extent, layer count, mip count
     *   and format are the caller's facts; the birth layout, usage, cube flag and view shape are decided here once so
     *   a texture and a stand-in cannot disagree about how an image is born.
     * - EVERY FALLIBLE STEP IS IN THE PREPARE PHASE: the image, its memory and its view are built before any command
     *   records a copy, so a refused view destroys an image no command names yet (review 19 `Z15`).
     *
     * @param what   What the image is for, in an error report (e.g. "a material texture").
     * @param width  Image width in pixels.
     * @param height Image height in pixels.
     * @param mips   Mip levels the image has.
     * @param layers Array layers: 1 for a 2D image, 6 for a cube.
     * @param format Sampled Vulkan format.
     * @param entry  Receives the image, its memory slice and its view; on false the helper already released what it built.
     * @param why    Receives the reason on failure, or null.
     * @return true when the image, its memory and its view all exist.
     */
    [[nodiscard]] bool createImageEntry(const char8_t* const    what,
                                        const std::uint32_t width,
                                        const std::uint32_t height,
                                        const std::uint32_t mips,
                                        const std::uint32_t layers,
                                        const VkFormat      format,
                                        Entry&              entry,
                                        vn::String*         why)
    {
        const bool          cube = layers == 6U;
        // THE DEVICE'S ANSWER FOR THIS FORMAT BEFORE ANY OBJECT: the image is created with SAMPLED and TRANSFER_DST,
        // and a format without either feature would fail validation on the view or the upload copy. Refused here as
        // the content path's ordinary upload failure, so the slot stays absent and reports its own sentence.
        if (physical != VK_NULL_HANDLE) {
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
            if (!supportsTextureFormat(properties.optimalTilingFeatures)) {
                if (why != nullptr) {
                    *why = vn::String(u8"vk: ") + what + u8" uses a pixel format this device cannot sample and upload";
                }
                return false;
            }
        }
        VkImageCreateInfo info{};
        info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType     = VK_IMAGE_TYPE_2D;
        info.extent.width  = width;
        info.extent.height = height;
        info.extent.depth  = 1U;
        info.mipLevels     = mips;
        info.arrayLayers   = layers;
        info.format        = format;
        info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        // A NEW IMAGE IS BORN IN THE TABLE'S Undefined ROW (see BarrierPlan): the record the upload starts from states
        // the same usage, so creation and the first barrier cannot disagree.
        info.initialLayout = stateOf(ImageLayout::Undefined).layout;
        info.usage         = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        info.samples       = VK_SAMPLE_COUNT_1_BIT;
        info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        if (cube) {
            info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        }

        if (table->vkCreateImage(device, &info, nullptr, &entry.image) != VK_SUCCESS) {
            entry.image = VK_NULL_HANDLE;
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8" could not be created";
            }
            return false;
        }

        VkMemoryRequirements requirements{};
        table->vkGetImageMemoryRequirements(device, entry.image, &requirements);

        entry.memory = allocator->allocate(requirements, MemoryPurpose::DeviceLocal, MemoryTiling::Optimal);
        if (!entry.memory.valid()) {
            destroyEntry(entry);
            if (why != nullptr) {
                *why = vn::String(u8"vk: the pool could not serve ") + what;
            }
            return false;
        }
        if (table->vkBindImageMemory(device, entry.image, entry.memory.memory, entry.memory.offset) != VK_SUCCESS) {
            destroyEntry(entry);
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8"'s memory could not be bound";
            }
            return false;
        }

        VkImageViewCreateInfo view{};
        view.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image                           = entry.image;
        view.viewType                        = cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
        view.format                          = format;
        view.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.baseMipLevel   = 0U;
        view.subresourceRange.levelCount     = mips;
        view.subresourceRange.baseArrayLayer = 0U;
        view.subresourceRange.layerCount     = layers;
        if (table->vkCreateImageView(device, &view, nullptr, &entry.view) != VK_SUCCESS) {
            entry.view = VK_NULL_HANDLE;
            destroyEntry(entry);
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8"'s view could not be created";
            }
            return false;
        }
        return true;
    }

    /**
     * @brief Creates the image and view for one texture revision.
     *
     * @param texture The texture whose description (size, format, mip count, layers) the objects are built for.
     * @param entry   Receives the image and view (the caller fills the revision).
     * @param why     Receives the reason on failure.
     * @return true when the objects exist.
     */
    [[nodiscard]] bool createTextureImage(const vn::graphics::Texture& texture, Entry& entry, vn::String* why)
    {
        const VkFormat format = formatOf(texture.format());
        if (format == VK_FORMAT_UNDEFINED) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: a material texture's pixel format has no sampled Vulkan spelling");
            }
            return false;
        }

        const auto width  = static_cast<std::uint32_t>(texture.width());
        const auto height = static_cast<std::uint32_t>(texture.height());
        // THE EXTENT IS THE DEVICE'S ANSWER (see setMaxTextureExtent and Capabilities::limits.max_texture_extent):
        // above it `vkCreateImage` is a spec-invalid call (`VUID-VkImageCreateInfo-extent-00944`, and `-00945` for a
        // cube), whose failure shape is the driver's and whose report would blame the memory. The ceiling is the
        // smaller of the 2-D and cube dimensions, so ONE comparison covers both shapes this backend builds.
        if (max_texture_extent != 0U && (width > max_texture_extent || height > max_texture_extent)) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: a material texture is ") + vn::String::number(width) + u8"x" +
                       vn::String::number(height) + u8" pixels; this device takes at most " +
                       vn::String::number(max_texture_extent) + u8" per side";
            }
            return false;
        }

        const auto layers = static_cast<std::uint32_t>(texture.layerCount());
        const auto mips   = static_cast<std::uint32_t>(texture.mipCount());
        return createImageEntry(u8"a material texture", width, height, mips, layers, format, entry, why);
    }

    /** @brief Gives a prepared upload back: it was never recorded, so nothing names it and it dies at once. */
    void discardStaged(StagedUpload& staged) const noexcept
    {
        destroyBuffer(staged.buffer, staged.memory);
        staged.regions.clear();
        staged.range = VkImageSubresourceRange{};
        staged.bytes = 0;
    }

    /**
     * @brief Creates the staging buffer for a part of an upload.
     *
     * @param bytes  Bytes the buffer must hold.
     * @param staged Receives the buffer and its slice.
     * @param what   What the upload is for, in an error report.
     * @param why    Receives the reason on failure, or null.
     * @return true when the buffer exists.
     */
    [[nodiscard]] bool createStaging(const VkDeviceSize bytes, StagedUpload& staged, const char8_t* what, vn::String* why) const
    {
        if (!createHostBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staged.buffer, staged.memory)) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8"'s staging buffer could not be created";
            }
            return false;
        }
        return true;
    }

    /**
     * @brief Maps a staged upload's buffer, giving the upload back when the mapping fails.
     *
     * @param staged The upload whose buffer is mapped.
     * @param what   What the upload is for, in an error report.
     * @param why    Receives the reason on failure, or null.
     * @return The mapped bytes, or null when the mapping failed (the upload is already discarded).
     */
    std::byte* mapStaging(StagedUpload& staged, const char8_t* what, vn::String* why)
    {
        auto* const mapped = static_cast<std::byte*>(allocator->map(staged.memory));
        if (mapped == nullptr) {
            discardStaged(staged);
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8"'s staging buffer could not be mapped";
            }
        }
        return mapped;
    }

    /**
     * @brief Builds the bytes one texture revision is filled from: ONE host-visible buffer with every layer and mip, and
     *        the copy regions that read it.
     *
     * @details
     * - THIS IS THE WHOLE FALLIBLE HALF OF AN UPLOAD (see the class note): it records no command, so a refusal here
     *   destroys what it built and leaves the caller's command buffer exactly as it found it - which is the property
     *   that lets the recording half answer no failure at all (review 19 `Z15`).
     * - ONE ALLOCATION AND ONE MAPPING FOR THE WHOLE UPLOAD: the layers of a cube map are regions of one buffer rather
     *   than six buffers, so a mid-way refusal cannot leave half the faces' staging behind - there is no half.
     * - EVERY LEVEL'S BASE IS ROUNDED to the format's texel block size (`bytesPerPixel`), the alignment
     *   `VkBufferImageCopy::bufferOffset` requires (VUID-vkCmdCopyBufferToImage-dstImage-07975). A level whose size is
     *   not a multiple of the block size (an odd `R8` mip, an `Rgb8` row, an `Rgba16Float` texel) still states a legal
     *   offset - the sizing walk and the writing walk round identically, which is what keeps the buffer and the
     *   regions the same layout.
     *
     * @param texture The texture whose CPU images are staged.
     * @param staged  Receives the buffer, its slice, the image range and the regions (populated only on true).
     * @param why     Receives the reason on failure.
     * @return true when every layer was copied into one buffer.
     */
    [[nodiscard]] bool prepareUpload(const vn::graphics::Texture& texture, StagedUpload& staged, vn::String* why)
    {
        const VkDeviceSize copy_alignment = static_cast<VkDeviceSize>(vn::imaging::bytesPerPixel(texture.format()));
        // THE TOTAL FIRST, from the same walk the copy below takes: every level of every layer, each starting on a
        // texel-block-aligned boundary.
        VkDeviceSize total                = 0;
        for (int layer = 0; layer < texture.layerCount(); ++layer) {
            const rptr<const vn::imaging::Image> image = texture.layer(layer);
            if (image == nullptr) {
                if (why != nullptr) {
                    *why = vn::String(u8"vk: a complete texture reported an empty layer");
                }
                return false;
            }
            for (int mip = 0; mip < image->mipCount(); ++mip) {
                total = alignedCopyOffset(total, copy_alignment) + static_cast<VkDeviceSize>(image->mipByteSize(mip));
            }
        }
        if (total == 0U) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: a material texture holds no bytes to copy");
            }
            return false;
        }
        if (!createStaging(total, staged, u8"a material texture", why)) {
            return false;
        }
        // THE POOL'S MAPPING IS PERSISTENT (see MemoryAllocator::map): a coherent block needs no flush, so a staging
        // buffer is written and forgotten rather than mapped and unmapped around one memcpy.
        auto* const mapped = mapStaging(staged, u8"a material texture", why);
        if (mapped == nullptr) {
            return false;
        }

        const auto layers = static_cast<std::uint32_t>(texture.layerCount());
        const auto mips   = static_cast<std::uint32_t>(texture.mipCount());
        VkDeviceSize base = 0;
        for (std::uint32_t layer = 0U; layer < layers; ++layer) {
            const rptr<const vn::imaging::Image> image = texture.layer(static_cast<int>(layer));
            // THE IMAGE'S OWN MIP COUNT, the same walk the sizing above took: a chain that disagreed with the texture's
            // would otherwise state regions for levels it does not hold.
            for (int mip = 0; mip < image->mipCount(); ++mip) {
                base                    = alignedCopyOffset(base, copy_alignment);
                const std::size_t bytes = image->mipByteSize(mip);
                std::memcpy(mapped + base, image->mipData(mip).data(), bytes);
                VkBufferImageCopy region{};
                region.bufferOffset                    = base;
                region.bufferRowLength                 = 0U;
                region.bufferImageHeight               = 0U;
                region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
                region.imageSubresource.mipLevel       = static_cast<std::uint32_t>(mip);
                region.imageSubresource.baseArrayLayer = layer;
                region.imageSubresource.layerCount     = 1U;
                region.imageOffset                     = VkOffset3D{ 0, 0, 0 };
                region.imageExtent                     = VkExtent3D{ static_cast<std::uint32_t>(image->mipWidth(mip)),
                                                                     static_cast<std::uint32_t>(image->mipHeight(mip)), 1U };
                staged.regions.push_back(region);
                // RESIDENCY WEIGHT: the texture bytes copied in, which is what a release has to make go down. The
                // alignment padding between levels is the copy's cost, not the image's size.
                staged.bytes += static_cast<std::uint64_t>(bytes);
                base += static_cast<VkDeviceSize>(bytes);
            }
        }

        // THE WHOLE IMAGE, NOT ITS LAYER 0: the copies below fill every layer and mip, and a barrier that names one
        // subresource leaves the rest UNDEFINED - which is what the validation layer reports at submit time for a
        // cube map's faces 1..5 (and what leaves them in TRANSFER_DST for the shader that samples them).
        staged.range.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        staged.range.baseMipLevel   = 0U;
        staged.range.levelCount     = mips;
        staged.range.baseArrayLayer = 0U;
        staged.range.layerCount     = layers;
        return true;
    }

    /**
     * @brief Records one PREPARED upload and leaves the image `SHADER_READ_ONLY_OPTIMAL`.
     *
     * @details
     * - IT ANSWERS NOTHING, AND THAT IS THE RULE (see the class note): every object it names was built by the prepare
     *   phase, so there is nothing left to refuse - and a command the driver already holds cannot be taken back, so a
     *   failure here could only be paid for by destroying something the command buffer names.
     * - ONE COPY COMMAND FOR THE WHOLE UPLOAD: the regions are one call's argument, so a cube map's six faces and their
     *   mips are a single `vkCmdCopyBufferToImage` rather than one per face.
     * - The staging buffer becomes the BATCH's here: only this driver's command buffer names it, so it is destroyed when
     *   that batch completes (`batchCompleted`) and parked when it never ran (`batchAbandoned`).
     *
     * @param entry    The image the copy fills.
     * @param staged   What the prepare phase built (its buffer is handed to @p book).
     * @param commands The frame's command buffer, outside any rendering instance.
     * @param book     The recording driver's books.
     * @param tally    Receives the barriers this recorded (see `BarrierTally`), or null.
     */
    void recordUpload(Entry& entry, StagedUpload& staged, VkCommandBuffer commands, Batch& book, BarrierTally* tally)
    {
        const ImageState from = stateOf(ImageLayout::Undefined);
        const ImageState to   = transferWriteState();

        const VkImageMemoryBarrier2 to_transfer = barrierBetween(entry.image, from, to, staged.range);
        recordBarrier(*table, commands, to_transfer, tally);

        // THE COPY NAMES THE ROW THE BARRIER ABOVE MOVED THE IMAGE INTO (`to`), not a second spelling of it (see
        // BarrierPlan).
        table->vkCmdCopyBufferToImage(commands, staged.buffer, entry.image, to.layout,
                                      static_cast<std::uint32_t>(staged.regions.size()), staged.regions.data());

        // THE SAME RANGE THE UPLOAD WRITES (every layer and mip): a single-subresource transition here would leave the
        // faces the descriptor samples in TRANSFER_DST, which is the layout error the app measured.
        const VkImageMemoryBarrier2 to_sampled = barrierBetween(entry.image, to, stateOf(ImageLayout::ShaderReadOnly), staged.range);
        recordBarrier(*table, commands, to_sampled, tally);

        book.staging.emplace_back(staged.buffer, staged.memory);
        staged.buffer = VK_NULL_HANDLE;
        staged.memory = MemorySlice{};
    }

    /**
     * @brief Creates and records one 1x1 white stand-in when it does not exist yet.
     *
     * @details
     * - THE TWO STAND-INS SHARE ONE BODY: the 2D and cube stand-ins differ only in their layer count and view type,
     *   so a copy path or a failure message stated twice is how they would come to disagree (`G1` / `G6`).
     * - PENDING UNTIL THIS BATCH COMPLETES (see the class note): the copy is recorded, not proven, and a batch that
     *   completes publishes the first copy as the shared constant while one that never ran drops its own (see
     *   `batchCompleted` / `batchAbandoned`). A frame of ANOTHER driver that needs a stand-in before then gets its own
     *   pending copy (Batch::stand_ins), never a view whose fill lives only in another driver's command buffer.
     *
     * @param kind     Which stand-in to ensure (2D or cube).
     * @param commands The command buffer the current frame is being recorded into.
     * @param batch    The driver recording the copy (see `BatchId`).
     * @param why      Receives the reason when it cannot be built, or null to ignore.
     * @param tally    Receives the barriers the upload recorded (see `BarrierTally`), or null.
     * @return The stand-in's view and its share (empty when it could not be built).
     */
    [[nodiscard]] TextureView ensureStandIn(const StandInKind kind,
                                            const VkCommandBuffer commands,
                                            const BatchId batch,
                                            vn::String* why,
                                            BarrierTally* tally)
    {
        if (device == VK_NULL_HANDLE || table == nullptr) {
            return {};
        }
        const std::size_t kind_index = static_cast<std::size_t>(kind);
        StandIn&          stand_in   = stand_ins[kind_index];
        if (stand_in.entry && stand_in.entry->view != VK_NULL_HANDLE) {
            return TextureView{ stand_in.entry->view, stand_in.entry };
        }
        // A COPY THIS DRIVER ALREADY RECORDED IS ITS OWN even before it is proven: its commands sit earlier in THIS
        // driver's command buffer, so draws later in the same submission see it. Another driver's pending copy is
        // NOT visible here - it gets its own entry and copy, because binding an image whose fill is only in another
        // command buffer (one that may not even be submitted yet) is the cross-driver race this publication rule
        // exists to prevent (`Batch::stand_ins`).
        Batch& book = batches[batch];
        if (book.stand_ins[kind_index] && book.stand_ins[kind_index]->view != VK_NULL_HANDLE) {
            return TextureView{ book.stand_ins[kind_index]->view, book.stand_ins[kind_index] };
        }
        const bool     cube = kind == StandInKind::Cube;
        const char8_t* what = cube ? u8"the 1x1 cube stand-in" : u8"the 1x1 stand-in";
        if (commands == VK_NULL_HANDLE) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8" was not prepared before the rendering instance began";
            }
            return {};
        }

        auto                entry  = std::make_shared<Entry>();
        const std::uint32_t layers = cube ? 6U : 1U;
        if (!createImageEntry(what, 1U, 1U, 1U, layers, VK_FORMAT_R8G8B8A8_UNORM, *entry, why)) {
            return {};
        }

        // THE BYTES, then the commands: one white pixel per face in one staging buffer, then the same record verb a
        // texture's upload uses (see recordUpload) - so the stand-in states no copy path of its own.
        constexpr std::size_t kPixelBytes = 4U;
        const VkDeviceSize    bytes       = static_cast<VkDeviceSize>(layers) * kPixelBytes;
        StagedUpload          staged;
        staged.range.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        staged.range.levelCount     = 1U;
        staged.range.layerCount     = layers;
        if (!createStaging(bytes, staged, what, why)) {
            destroyEntry(*entry);
            return {};
        }
        auto* const mapped = mapStaging(staged, what, why);
        if (mapped == nullptr) {
            destroyEntry(*entry);
            return {};
        }
        const std::uint8_t white[4]{ 255U, 255U, 255U, 255U };
        for (std::uint32_t layer = 0U; layer < layers; ++layer) {
            std::memcpy(mapped + static_cast<std::size_t>(layer) * kPixelBytes, white, sizeof(white));
        }
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = layers;
        region.imageExtent                 = VkExtent3D{ 1U, 1U, 1U };
        staged.regions.push_back(region);
        staged.bytes = bytes;
        entry->bytes = bytes;

        recordUpload(*entry, staged, commands, book, tally);
        addPending(entry->bytes);
        book.stand_ins[kind_index] = std::move(entry);
        return TextureView{ book.stand_ins[kind_index]->view, book.stand_ins[kind_index] };
    }

    /** @brief Gets one stand-in's view, or null before it exists (see StandIn). */
    VkImageView standInView(const StandInKind kind) const noexcept
    {
        const StandIn& stand_in = stand_ins[static_cast<std::size_t>(kind)];
        return stand_in.entry ? stand_in.entry->view : VK_NULL_HANDLE;
    }
};

ContentImages::ContentImages()
  : impl(std::make_unique<Impl>())
{
}

ContentImages::~ContentImages()
{
    destroy();
}

std::uint32_t textureFormatFeatures() noexcept
{
    return VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
}

bool supportsTextureFormat(const std::uint32_t optimal_tiling_features) noexcept
{
    return (optimal_tiling_features & textureFormatFeatures()) == textureFormatFeatures();
}

bool ContentImages::create(const VolkDeviceTable& table,
                           const VkDevice          device,
                           const VkPhysicalDevice  physical,
                           MemoryAllocator&        allocator,
                           const ContentLock::Lock& held)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table     = &table;
    impl->device    = device;
    impl->physical  = physical;
    impl->allocator = &allocator;
    // The stand-in sampler reads the 1x1 white stand-in; it is also what an absent slot is sampled with.
    impl->stand_in_sampler = samplerFor(vn::graphics::Sampler{}, held);
    if (impl->stand_in_sampler == VK_NULL_HANDLE) {
        destroy(); // a refused stand-in sampler leaves no half-built cache behind (see the header)
        return false;
    }
    return true;
}

void ContentImages::setMaxAnisotropy(const float max_anisotropy, const ContentLock::Lock& held) noexcept
{
    (void)held;
    // BELOW 2 THERE IS NOTHING TO FILTER ANISOTROPICALLY: the value is clamped up to 1 so a caller cannot build a
    // sampler with a meaningless factor.
    impl->max_anisotropy = max_anisotropy >= 1.0F ? max_anisotropy : 1.0F;
}

void ContentImages::setMaxTextureExtent(const std::uint32_t max_extent, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->max_texture_extent = max_extent;
}

void ContentImages::setMaxSamplerLodBias(const float max_lod_bias, const ContentLock::Lock& held) noexcept
{
    (void)held;
    // THE SPEC COMPARES THE ABSOLUTE VALUE, so the clamp is symmetric: a device answer below zero is not a smaller
    // range, it is no range at all, and 0 keeps every bias at 0 rather than inverting the sign.
    impl->max_sampler_lod_bias = max_lod_bias >= 0.0F ? max_lod_bias : 0.0F;
}

void ContentImages::setMaxSamplerCount(const std::uint32_t max_samplers, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->max_sampler_count = max_samplers;
}

void ContentImages::setSamplerMirrorClampToEdge(const bool enabled, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->sampler_mirror_clamp_to_edge = enabled;
}

void ContentImages::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->park = std::move(park);
}

void ContentImages::destroy() noexcept
{
    // A TEARDOWN DESTROYS, IT DOES NOT PARK (see releaseLater): the device has idled its queue before calling this,
    // and a park recorded here would outlive the queue that would have run it.
    impl->park = {};
    if (impl->device != VK_NULL_HANDLE && impl->table != nullptr) {
        for (auto& [texture, entry] : impl->textures) {
            (void)texture;
            impl->destroyEntry(*entry);
        }
        impl->textures.clear();
        for (auto& [batch, entry] : impl->batches) {
            (void)batch;
            for (auto& [key, pending] : entry.pending) {
                (void)key;
                impl->destroyEntry(*pending);
            }
            for (std::shared_ptr<Impl::Entry>& pending_stand_in : entry.stand_ins) {
                if (pending_stand_in != nullptr) {
                    impl->destroyEntry(*pending_stand_in);
                }
            }
            for (std::shared_ptr<Impl::Entry>& retired : entry.retired) {
                impl->destroyEntry(*retired);
            }
            for (auto& [buffer, memory] : entry.staging) {
                impl->destroyBuffer(buffer, memory);
            }
        }
        impl->batches.clear();
        for (auto& [sampler, handle] : impl->samplers) {
            (void)sampler;
            if (handle != VK_NULL_HANDLE) {
                impl->table->vkDestroySampler(impl->device, handle, nullptr);
            }
        }
        impl->samplers.clear();
        for (Impl::StandIn& stand_in : impl->stand_ins) {
            if (stand_in.entry) {
                impl->destroyEntry(*stand_in.entry);
            }
            stand_in = Impl::StandIn{};
        }
    }
    // The stand-in sampler is one of `samplers` (created through samplerFor), so it was destroyed with them.
    impl->resident_by_id.clear();
    impl->stand_in_sampler     = VK_NULL_HANDLE;
    impl->table                = nullptr;
    impl->device               = VK_NULL_HANDLE;
    impl->physical             = VK_NULL_HANDLE;
    impl->allocator            = nullptr;
    impl->built                = 0;
    impl->uploaded_bytes       = 0;
    impl->released             = 0;
    impl->bytes_total          = 0;
    impl->pending_count_       = 0;
    impl->pending_bytes_       = 0;
    impl->stand_in_requests    = 0;
    impl->sampler_lookups      = 0;
    impl->max_anisotropy       = 1.0F;
    impl->max_sampler_lod_bias = 2.0F;
    impl->max_sampler_count    = 0U;
    impl->max_texture_extent   = 0U;
    impl->sampler_mirror_clamp_to_edge = false;
}

ContentImages::Progress ContentImages::progress(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    Progress out;
    out.builds     = impl->built;
    out.bytes      = impl->uploaded_bytes;
    out.releases   = impl->released;
    out.live       = static_cast<std::uint32_t>(impl->textures.size());
    out.live_bytes = impl->bytes_total;
    out.stand_in_requests = impl->stand_in_requests;
    out.sampler_lookups   = impl->sampler_lookups;
    // WHAT IS NOT PUBLISHED YET: maintained where the pending books change (review 56), so "resident" and "recorded"
    // cannot be the same number by accident and a frame's `contentNumbers()` costs O(1), not O(pending uploads).
    out.pending       = impl->pending_count_;
    out.pending_bytes = impl->pending_bytes_;
    return out;
}

std::size_t ContentImages::releaseTexture(const vn::graphics::Texture& texture, const ContentLock::Lock& held)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0U;
    }
    std::size_t                    dropped = 0U;
    const vn::graphics::ContentRef ref     = texture.ref();
    // EVERY REVISION OF THIS TEXTURE GOES: an announcement names the OBJECT, not one version of it (the rule
    // `ContentGeometry::dropUploads` states for a buffer), so a superseded or pending revision leaves with the
    // current one. THE IMAGES LEAVE THE TABLE NOW AND THE OBJECTS FOLLOW LATER (see releaseLater): the next frame
    // uploads the texture again, while a frame that already resolved the view keeps its share until the watermark.
    if (const auto indexed = impl->resident_by_id.find(ref.id); indexed != impl->resident_by_id.end()) {
        const auto resident = impl->textures.find(indexed->second);
        if (resident != impl->textures.end()) {
            impl->bytes_total -= resident->second->bytes;
            std::shared_ptr<Impl::Entry> doomed = std::move(resident->second);
            impl->textures.erase(resident);
            impl->parkEntry(std::move(doomed));
            ++dropped;
        }
        impl->resident_by_id.erase(indexed);
    }
    // A COPY THAT IS NOT PUBLISHED YET GOES THE SAME WAY: a promotion must not resurrect a texture the host let go, so
    // the pending entry leaves its batch now - and its objects are parked like any other, because the batch's command
    // buffer may still be recording them.
    for (auto& [batch, book] : impl->batches) {
        (void)batch;
        for (auto pending = book.pending.begin(); pending != book.pending.end();) {
            if (pending->first.id != ref.id) {
                ++pending;
                continue;
            }
            std::shared_ptr<Impl::Entry> doomed = std::move(pending->second);
            impl->removePending(doomed->bytes);
            pending = book.pending.erase(pending);
            impl->parkEntry(std::move(doomed));
            ++dropped;
        }
    }
    if (dropped > 0U) {
        impl->released += dropped;
    }
    return dropped;
}

std::uint32_t ContentImages::sweepUnheldTextures(const ContentLock::Lock& held) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return 0;
    }
    std::uint32_t withdrawn = 0;
    for (auto entry = impl->textures.begin(); entry != impl->textures.end();) {
        auto next = entry;
        ++next;
        const std::shared_ptr<Impl::Entry>& candidate = entry->second;
        // THE ENTRY'S WEAK HANDLE AND ITS KEY ARE THE PROBE (see the header): a material slot or a pass' imported
        // input holds its own share of the texture, so a texture still named by content is alive - and when the SAME
        // object moves to a newer revision, the row's key names a revision nobody can ask for again (`viewFor` looks
        // the current `ref()` up), so it ends here too - the arm `StreamEntry::sourceIsStale` gives the stream table.
        bool unheld = candidate == nullptr;
        if (!unheld) {
            const vn::sptr<const vn::graphics::Texture> live = candidate->source.lock();
            unheld = live == nullptr || live->ref() != candidate->key;
        }
        if (unheld) {
            const vn::graphics::Handle id = entry->first.id;
            std::shared_ptr<Impl::Entry> doomed = std::move(entry->second);
            impl->textures.erase(entry);
            if (const auto indexed = impl->resident_by_id.find(id);
                indexed != impl->resident_by_id.end() && indexed->second.id == id)
            {
                impl->resident_by_id.erase(indexed);
            }
            if (doomed != nullptr) {
                impl->bytes_total -= doomed->bytes;
                impl->parkEntry(std::move(doomed));
            }
            ++impl->released;
            ++withdrawn;
        }
        entry = next;
    }
    return withdrawn;
}

ContentImages::BatchId ContentImages::openBatch(const ContentLock::Lock& held) noexcept
{
    (void)held;
    // IDS START AT 1 AND ARE NEVER REUSED (see BatchId): 0 is "nobody", and the driver holds the token from
    // `createScratch()` to `destroyScratch()`.
    return impl->next_batch_++;
}

void ContentImages::closeBatch(const BatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    // THE DRIVER GUARANTEES THE BOOK WAS CLOSED BY `endFrame` (see the header), so dropping it releases nothing - it
    // only removes an empty entry a driver that never framed would leave behind.
    impl->batches.erase(batch);
}

void ContentImages::batchCompleted(const BatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    const auto found = impl->batches.find(batch);
    if (found == impl->batches.end()) {
        return;
    }
    Impl::Batch& book = found->second;
    // PROMOTION: what this batch's command buffer copied is provable now, so the table may serve it (see the class
    // note). A revision the new one replaces leaves `live_bytes` and joins `retired` below - the entry never stopped
    // being resident, it was replaced.
    for (auto& [pending_key, entry] : book.pending) {
        const vn::graphics::ContentRef key   = pending_key;
        const std::uint64_t            bytes = entry->bytes;
        impl->removePending(bytes);
        const vn::sptr<const vn::graphics::Texture> live_source = entry->source.lock();
        if (live_source == nullptr || live_source->ref() != key) {
            // THE TEXTURE ENDED OR MOVED PAST THIS REVISION WHILE ITS COPY WAS IN FLIGHT (review 57): nothing can ask
            // for this revision again; publish nothing - its image is parked with the batch's other objects, and the
            // resident row the promotion would have replaced is this frame end's sweep's. A live source whose ref
            // moved is the same stale row the geometry stream table retires at batchCompleted.
            book.retired.push_back(std::move(entry));
            continue;
        }
        // ONE RESIDENT REVISION PER TEXTURE: the table may hold the same revision (a competitor's copy) or an earlier
        // one (the texture was edited while this copy was in flight), so the resident row is looked up by KEY OR ID -
        // a promotion replaces what the texture held rather than adding a second row for the same object. The id index
        // (review 56) finds the row in O(1) instead of walking every resident texture on each first-time upload.
        auto resident = impl->textures.find(key);
        if (resident == impl->textures.end()) {
            if (const auto indexed = impl->resident_by_id.find(key.id); indexed != impl->resident_by_id.end()) {
                const auto by_key = impl->textures.find(indexed->second);
                if (by_key != impl->textures.end()) {
                    resident = by_key;
                }
            }
        }
        if (resident != impl->textures.end()) {
            if (resident->first != key && key.revision < resident->first.revision) {
                // AN OLDER REVISION THAT FINISHED AFTER A NEWER ONE NEVER REPLACES IT: this copy is retired and the
                // newer row stays resident (revisions only move forward: see Texture::setLayer).
                book.retired.push_back(std::move(entry));
                continue;
            }
            impl->bytes_total -= resident->second->bytes;
            book.retired.push_back(std::move(resident->second));
            if (resident->first == key) {
                resident->second = std::move(entry);
            }
            else {
                impl->textures.erase(resident);
                impl->textures.emplace(key, std::move(entry));
                impl->resident_by_id.insert_or_assign(key.id, key);
            }
        }
        else {
            impl->textures.emplace(key, std::move(entry));
            impl->resident_by_id.insert_or_assign(key.id, key);
        }
        impl->bytes_total += bytes;
    }
    book.pending.clear();
    // THE 1x1 STAND-INS are published by the same evidence (see ensureStandIn): the first copy to complete becomes the
    // shared constant every later frame binds; a competing driver's copy is retired with the replaced images below.
    for (std::size_t kind = 0U; kind < book.stand_ins.size(); ++kind) {
        const std::shared_ptr<Impl::Entry>& stand_in_entry = book.stand_ins[kind];
        if (stand_in_entry == nullptr) {
            continue;
        }
        impl->removePending(stand_in_entry->bytes);
        if (impl->stand_ins[kind].entry == nullptr) {
            impl->stand_ins[kind].entry = stand_in_entry;
        }
        else if (impl->stand_ins[kind].entry != stand_in_entry) {
            book.retired.push_back(stand_in_entry);
        }
    }
    book.stand_ins = {};
    // THE STAGING BUFFERS MAY GO NOW: only THIS driver's command buffer named them, and its fence has been waited.
    for (auto& [buffer, memory] : book.staging) {
        impl->destroyBuffer(buffer, memory);
    }
    book.staging.clear();
    // THE REPLACED IMAGES ARE PARKED, NOT DESTROYED (see releaseLater): another driver's frame may have resolved the
    // view this driver replaced and still be recording, so only the entry's own share count proves nobody can sample
    // them.
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    impl->batches.erase(found);
}

void ContentImages::batchAbandoned(const BatchId batch, const ContentLock::Lock& held) noexcept
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return;
    }
    const auto found = impl->batches.find(batch);
    if (found == impl->batches.end()) {
        return;
    }
    Impl::Batch& book = found->second;
    // PARKED, NOT DESTROYED (see the header): a submit that failed may still have executed part of the command buffer,
    // so what the driver could name waits for the device's watermark - and what was never published never becomes
    // resident, which is the whole point (the resident entry a promotion would have replaced stays).
    for (auto& [key, entry] : book.pending) {
        (void)key;
        if (entry != nullptr) {
            impl->removePending(entry->bytes);
        }
        impl->parkEntry(std::move(entry));
    }
    book.pending.clear();
    // THIS BATCH'S UNPROVEN 1x1 STAND-INS GO WITH THEM: they are one pixel each and rebuilt on demand, so a copy
    // nobody filled must not outlive the frame that failed to fill it. A stand-in another batch already published is
    // untouched (the published table is not per batch).
    for (std::shared_ptr<Impl::Entry>& pending_stand_in : book.stand_ins) {
        if (pending_stand_in != nullptr) {
            impl->removePending(pending_stand_in->bytes);
            impl->parkEntry(std::move(pending_stand_in));
        }
    }
    book.stand_ins = {};
    // THE STAGING IS PARKED FOR THE SAME REASON the images are: the copy that read it may have run.
    for (auto& [buffer, memory] : book.staging) {
        impl->parkBuffer(buffer, memory);
    }
    book.staging.clear();
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    impl->batches.erase(found);
}

bool ContentImages::hasPendingUploads(const BatchId batch, const ContentLock::Lock& held) const noexcept
{
    (void)held;
    // THE BATCH'S OWN BOOKS ARE THE LEDGER: a staging buffer exists from "a copy was recorded" until "that copy
    // completed", and a pending entry from the same moment until it is published - so either being non-empty means
    // this batch has recorded work that has not run yet.
    const auto found = impl->batches.find(batch);
    return found != impl->batches.end() && (!found->second.staging.empty() || !found->second.pending.empty() ||
                                            found->second.stand_ins[0] != nullptr || found->second.stand_ins[1] != nullptr);
}

ContentImages::TextureView ContentImages::viewFor(const vn::sptr<const vn::graphics::Texture>& texture,
                                                  const VkCommandBuffer                        commands,
                                                  const BatchId                                batch,
                                                  const ContentLock::Lock&                     held,
                                                  vn::String*                                  why,
                                                  BarrierTally*                              tally)
{
    (void)held;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return {};
    }
    if (!texture->isComplete()) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a material texture is still being filled (an incomplete texture is not sampled)");
        }
        return {};
    }

    // ITS IDENTITY IS THE KEY (`C8`): `(id, revision)` is what this texture IS, the registry never hands the id to a
    // later object, so a row found under this ref is this revision's image - there is no address and no revision left
    // to compare, which is what deletes the guard this lookup used to carry.
    const vn::graphics::ContentRef ref   = texture->ref();
    const auto                     found = impl->textures.find(ref);
    if (found != impl->textures.end()) {
        return TextureView{ found->second->view, found->second };
    }
    // A COPY THIS BATCH ALREADY RECORDED IS ITS OWN, though it is not yet anyone else's: a frame that samples one
    // texture twice must not copy it twice, and another driver must not see it before the copy is proven (see
    // batchCompleted).
    Impl::Batch& book = impl->batches[batch];
    if (const auto pending = book.pending.find(ref); pending != book.pending.end()) {
        return TextureView{ pending->second->view, pending->second };
    }
    // NOTHING SERVES IT YET, so its copy is recorded here - and a copy may not be recorded inside a rendering instance:
    // the frame head records every upload before the first pass begins (see ContentPlanner::resolveTextures).
    if (commands == VK_NULL_HANDLE) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a material texture was not prepared before its rendering instance began");
        }
        return {};
    }

    auto entry    = std::make_shared<Impl::Entry>();
    entry->source = texture;
    entry->key    = ref;
    // PREPARE, THEN RECORD (see the class note). The image and the bytes it will be filled from are built FIRST, so a
    // refusal releases objects no command names yet - and the recording half, which runs only once everything exists,
    // has nothing left to refuse (review 19 `Z15`: a mid-record failure used to destroy an image the command buffer
    // already held a barrier and copies for, and the frame then submitted that command buffer).
    if (!impl->createTextureImage(*texture, *entry, why)) {
        return {};
    }
    Impl::StagedUpload staged;
    if (!impl->prepareUpload(*texture, staged, why)) {
        impl->destroyEntry(*entry);
        return {};
    }
    entry->bytes = staged.bytes;
    impl->recordUpload(*entry, staged, commands, book, tally);

    // THE BOOKS: built and copied now, RESIDENT only when THIS BATCH COMPLETES (see batchCompleted). The resident entry
    // this revision will replace stays exactly where it is until then - a frame that never ran must leave the last
    // proven revision in place (see batchAbandoned).
    ++impl->built;
    impl->uploaded_bytes += entry->bytes;
    impl->addPending(entry->bytes);
    const std::shared_ptr<Impl::Entry> recorded = entry;
    book.pending.emplace(ref, std::move(entry));
    return TextureView{ recorded->view, recorded };
}

VkSampler ContentImages::samplerFor(const vn::graphics::Sampler& sampler, const ContentLock::Lock& held, vn::String* why)
{
    (void)held;
    ++impl->sampler_lookups;
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr) {
        return VK_NULL_HANDLE;
    }
    if (const auto cached = impl->samplers.find(sampler); cached != impl->samplers.end()) {
        return cached->second;
    }

    // A STATE THE DRIVER CANNOT BE HANDED IS REFUSED BY NAME, never mapped to the nearest legal one (see `Sampler`):
    // a non-finite field makes `vkCreateSampler` a spec-invalid call (and a NaN would also never equal itself, so the
    // cache would grow one sampler per frame), and an inverted LOD range satisfies no level at all - answering it with
    // a different range would silently change what the host authored. The caller keeps its default sampler.
    if (!std::isfinite(sampler.lod_bias) || !std::isfinite(sampler.min_lod) || !std::isfinite(sampler.max_lod) || !std::isfinite(sampler.anisotropy)) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler states a non-finite lod_bias / min_lod / max_lod / anisotropy value; "
                              u8"the slot reads with the default sampler");
        }
        return VK_NULL_HANDLE;
    }
    if (sampler.min_lod > sampler.max_lod) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler asks for its LOD range to start after it ends (min_lod > max_lod, "
                              u8"VUID-VkSamplerCreateInfo-maxLod-01973); the slot reads with the default sampler");
        }
        return VK_NULL_HANDLE;
    }
    const bool mirror_clamp = sampler.address_u == vn::graphics::Sampler::AddressMode::MirrorClampToEdge ||
                              sampler.address_v == vn::graphics::Sampler::AddressMode::MirrorClampToEdge ||
                              sampler.address_w == vn::graphics::Sampler::AddressMode::MirrorClampToEdge;
    if (mirror_clamp && !impl->sampler_mirror_clamp_to_edge) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: a sampler asks for address mode MirrorClampToEdge, which this device does not "
                              u8"offer (the samplerMirrorClampToEdge feature is not enabled); the slot reads with the "
                              u8"default sampler");
        }
        return VK_NULL_HANDLE;
    }
    // THE DEVICE'S SAMPLER COUNT IS A CORRECTNESS BOUND, not a cost: the spec's note on `maxSamplerAllocationCount`
    // says exceeding it is undefined behaviour, so the state that would be the (N+1)th is refused rather than created.
    // Samplers are never evicted: a cached descriptor set (and an in-flight frame) may still name one, and proving
    // otherwise would need a lifetime protocol with no consumer today (see `vk-backend.md` 2.27).
    if (impl->max_sampler_count != 0U && impl->samplers.size() >= static_cast<std::size_t>(impl->max_sampler_count)) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: this device holds at most ") + vn::String::number(static_cast<unsigned long long>(impl->max_sampler_count)) +
                   u8" sampler states and every one is in use; the slot reads with the default sampler "
                   u8"(see Capabilities::limits.max_sampler_count)";
        }
        return VK_NULL_HANDLE;
    }

    VkSamplerCreateInfo info{};
    info.sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter               = filterOf(sampler.mag_filter);
    // THE MIPMAP AXIS IS `mipmapMode`'S, NOT THE MIN FILTER'S (Vulkan's composition, unlike OpenGL's single enum):
    // `minFilter` filters WITHIN a level and `mipmapMode` BETWEEN two (the spec's OpenGL-mapping note pairs
    // `VK_FILTER_LINEAR` + `MIPMAP_MODE_NEAREST` with `GL_LINEAR_MIPMAP_NEAREST`), while `minLod` / `maxLod` /
    // `mipLodBias` below choose the level - Vulkan always mip-selects when the view has levels. So the base
    // spelling here is the whole mapping, and a `VK_FILTER_*_MIPMAP_*` value would state the mip half twice.
    // A host pins the base level with `maxLod = 0` (the spec defines that as always-magnification, so the MAG
    // filter is what such a sampler applies). Witness: `VkContentDrawTest.ASamplerReadsTheMipLevelItsLodClampNames`.
    info.minFilter               = filterOf(sampler.min_filter);
    info.mipmapMode              = mipmapModeOf(sampler.mipmap_mode);
    info.addressModeU            = addressModeOf(sampler.address_u);
    info.addressModeV            = addressModeOf(sampler.address_v);
    info.addressModeW            = addressModeOf(sampler.address_w);
    info.borderColor             = borderColorOf(sampler.border_color);
    // THE REQUESTS ARE CLAMPED, NEVER SILENTLY IGNORED: a factor above the device's maximum, or a bias whose
    // magnitude is past `maxSamplerLodBias`, is an invalid sampler (`VUID-VkSamplerCreateInfo-maxAnisotropy-01728`,
    // `VUID-VkSamplerCreateInfo-mipLodBias-01069`), so the answer is the device's best - and 1 (feature off) keeps
    // `anisotropyEnable` false, which is what the spec requires beside a maximum of 1.
    const float anisotropy       = std::clamp(sampler.anisotropy, 1.0F, impl->max_anisotropy);
    const float lod_bias         = std::clamp(sampler.lod_bias, -impl->max_sampler_lod_bias, impl->max_sampler_lod_bias);
    info.anisotropyEnable        = anisotropy > 1.0F ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy           = anisotropy;
    info.compareEnable           = VK_FALSE;
    info.compareOp               = VK_COMPARE_OP_NEVER;
    info.minLod                  = sampler.min_lod;
    info.maxLod                  = sampler.max_lod;
    info.mipLodBias              = lod_bias;
    info.unnormalizedCoordinates = VK_FALSE;

    VkSampler handle = VK_NULL_HANDLE;
    if (impl->table->vkCreateSampler(impl->device, &info, nullptr, &handle) != VK_SUCCESS) {
        if (why != nullptr) {
            *why = vn::String(u8"vk: vkCreateSampler refused the sampler state (see the loader's report)");
        }
        return VK_NULL_HANDLE;
    }
    impl->samplers.emplace(sampler, handle);
    return handle;
}

ContentImages::StandInViews
ContentImages::ensureStandIns(const VkCommandBuffer commands, const BatchId batch, const ContentLock::Lock& held, vn::String* why, BarrierTally* tally)
{
    (void)held;
    ++impl->stand_in_requests;
    StandInViews views;
    views.two_d = impl->ensureStandIn(Impl::StandInKind::D2, commands, batch, why, tally);
    if (views.two_d.view != VK_NULL_HANDLE) {
        // The cube stand-in is paired with the 2D one (see standInCubeView): a failure there leaves the 2D view usable
        // and shows as a null cube view rather than in this call's `why`.
        views.cube = impl->ensureStandIn(Impl::StandInKind::Cube, commands, batch, nullptr, tally);
    }
    return views;
}

VkImageView ContentImages::standInView(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->standInView(Impl::StandInKind::D2);
}

VkImageView ContentImages::standInCubeView(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->standInView(Impl::StandInKind::Cube);
}

VkSampler ContentImages::standInSampler(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->stand_in_sampler;
}

VN_BACKEND_VK_NS_END

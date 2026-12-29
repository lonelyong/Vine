#include <vine/backend_vk/internal/ContentImages.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <volk.h>

#include <vine/Ptr.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ContentUploadBatches.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/ContentUploadBatch.hpp>
#include <vine/backend_vk/internal/HostBuffer.hpp>
#include <vine/backend_vk/internal/ImageResource.hpp>
#include <vine/backend_vk/internal/SamplerCache.hpp>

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
        ResourceToken                    view_token{};
    };

    /**
     * @brief One refused texture revision: the texture revision that failed and the sentence its later lookups receive.
     *
     * @details
     * - REMEMBERED PER `(id, revision)` like `StreamEntry::failed`: a refused upload costs one prepare attempt (and one
     *   failed allocation) until the revision moves, the host releases the texture, or the unheld sweep ends the row.
     *   The weak handle names the source without holding it; the key is the identity the refusal describes.
     */
    struct FailedUpload {
        vn::wptr<const vn::graphics::Texture> source;
        vn::String                            reason;
    };

    const VolkDeviceTable* table{ nullptr };
    VkDevice               device{ VK_NULL_HANDLE };
    /// The immutable session device facts (borrowed; cleared before facts release).
    const DeviceFacts* facts{ nullptr };
    ResourceTokens*    tokens{ nullptr };
    /// The device's memory pool (borrowed: the device owns it and outlives this cache).
    MemoryAllocator* allocator{ nullptr };

    /// The device's park seam (see ContentRetirement). Empty destroys immediately (before initialize, during teardown).
    ContentRetirement retirement{};

    std::unordered_map<vn::graphics::ContentRef, std::shared_ptr<Entry>> textures;
    /// Resident rows by texture id: the table holds one revision per texture, so the id maps to its current
    /// key and promotion/release find the row they replace without scanning every resident texture.
    std::unordered_map<vn::graphics::Handle, vn::graphics::ContentRef> resident_by_id;
    /// Refused texture revisions, keyed by `(id, revision)`: checked by `viewFor` before any allocation is attempted.
    std::unordered_map<vn::graphics::ContentRef, FailedUpload> failed_textures;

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
    struct Batch final : detail::UploadBatch<vn::graphics::ContentRef, Entry> {
        std::vector<std::shared_ptr<Entry>> retired;
        /// THIS driver's stand-ins while their copies are unproven, indexed by StandInKind. A second driver that needs
        /// one while the first is still recording gets its own entry and copy instead of binding an image whose copy
        /// only exists in another command buffer (see ensureStandIn / batchCompleted).
        std::array<std::shared_ptr<Entry>, 2U> stand_ins{};
    };
    std::unordered_map<ContentBatchId, Batch> batches;
    /// Batch books created, cumulative (see Progress::batch_books): a persistent book is reused across a driver's frames.
    std::uint64_t batch_books_{ 0 };
    /// The next batch id (see openBatch): starts at 1 and is never reused, so no batch is 0 ("nobody").
    ContentBatchId next_batch_{ 1 };

    /** @brief Gets the driver's book, creating it on the first upload (the book then survives every frame until closeBatch). */
    Batch& batchBook(const ContentBatchId batch)
    {
        const auto inserted = batches.try_emplace(batch);
        if (inserted.second) {
            ++batch_books_;
        }
        return inserted.first->second;
    }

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

    /// The device samplers this cache serves and the limits they are created against (see SamplerCache).
    SamplerCache sampler_cache{};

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

    /// The numbers a report reads (see Progress): cumulative builds/copies/releases, plus the status counts.
    std::uint64_t built{ 0 };
    std::uint64_t uploaded_bytes{ 0 };
    std::uint64_t released{ 0 };
    std::uint64_t bytes_total{ 0 };
    /// Pending copies maintained where the batch books change, so `progress()` is O(1) instead of walking
    /// every batch's pending map on each of a frame's content-number reads.
    std::uint32_t pending_count_{ 0 };
    std::uint64_t pending_bytes_{ 0 };
    /// Cache-lookup witness (see Progress): how often the frame head asked for the stand-ins (the sampler witness
    /// lives on SamplerCache).
    std::uint64_t stand_in_requests{ 0 };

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

    /** @brief Destroys one uploaded image entry (idempotent). */
    void destroyEntry(Entry& entry) const noexcept
    {
        detail::destroyImageView(*table, device, entry.view);
        detail::destroyImage(*table, device, *allocator, entry.image, entry.memory);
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
        retirement.releaseLater(named, [target = this, entry = std::move(entry)]() { target->destroyEntry(*entry); });
    }

    /**
     * @brief Parks one staging buffer (no entry owns it, so the park probe is empty).
     *
     * @param buffer The buffer to destroy.
     * @param memory The pool range it is bound into.
     */
    void parkBuffer(VkBuffer buffer, MemorySlice memory)
    {
        retirement.releaseLater(std::weak_ptr<const void>{},
                                [target = this, buffer, memory]() mutable { target->destroyBuffer(buffer, memory); });
    }

    /**
     * @brief Creates an image, binds it to device-local memory and creates the view the sampler reads.
     *
     * @details
     * - THE ONE IMAGE-CREATION BODY for a texture revision and both 1x1 stand-ins: the extent, layer count, mip count
     *   and format are the caller's facts; the shared birth rules and the memory/view mechanics come from
     *   `ImageResource` (`G1` / `G6`), so a texture and a stand-in cannot disagree about how an image is born.
     * - EVERY FALLIBLE STEP IS IN THE PREPARE PHASE: the image, its memory and its view are built before any command
     *   records a copy, so a refused view destroys an image no command names yet.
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
        if (facts != nullptr && !supportsTextureFormat(facts->optimalTilingFeatures(format))) {
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8" uses a pixel format this device cannot sample and upload";
            }
            return false;
        }
        detail::ImageSpec image_spec{};
        image_spec.width        = width;
        image_spec.height       = height;
        image_spec.format       = format;
        image_spec.usage        = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        image_spec.mip_levels   = mips;
        image_spec.array_layers = layers;
        if (cube) {
            image_spec.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        }
        const detail::ImageCreateError creation = detail::createImage(*table, device, *allocator, image_spec, entry.image, entry.memory);
        if (creation != detail::ImageCreateError::None) {
            if (why != nullptr) {
                if (creation == detail::ImageCreateError::CreateFailed) {
                    *why = vn::String(u8"vk: ") + what + u8" could not be created";
                }
                else if (creation == detail::ImageCreateError::MemoryRefused) {
                    *why = vn::String(u8"vk: the pool could not serve ") + what;
                }
                else {
                    *why = vn::String(u8"vk: ") + what + u8"'s memory could not be bound";
                }
            }
            return false;
        }

        detail::ImageViewSpec view_spec{};
        view_spec.image        = entry.image;
        view_spec.view_type    = cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
        view_spec.format       = format;
        view_spec.mip_levels   = mips;
        view_spec.array_layers = layers;
        if (!detail::createImageView(*table, device, view_spec, entry.view)) {
            destroyEntry(entry);
            if (why != nullptr) {
                *why = vn::String(u8"vk: ") + what + u8"'s view could not be created";
            }
            return false;
        }
        entry.view_token = tokens != nullptr ? tokens->mint() : ResourceToken{};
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
        // THE EXTENT IS THE DEVICE'S ANSWER (see DeviceFacts::max_texture_extent and Capabilities::limits.max_texture_extent):
        // above it `vkCreateImage` is a spec-invalid call (`VUID-VkImageCreateInfo-extent-00944`, and `-00945` for a
        // cube), whose failure shape is the driver's and whose report would blame the memory. The ceiling is the
        // smaller of the 2-D and cube dimensions, so ONE comparison covers both shapes this backend builds.
        const std::uint32_t max_texture_extent = facts != nullptr ? facts->max_texture_extent : 0U;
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
     *   that lets the recording half answer no failure at all.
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
            return TextureView{ stand_in.entry->view, stand_in.entry, stand_in.entry->view_token };
        }
        // A COPY THIS DRIVER ALREADY RECORDED IS ITS OWN even before it is proven: its commands sit earlier in THIS
        // driver's command buffer, so draws later in the same submission see it. Another driver's pending copy is
        // NOT visible here - it gets its own entry and copy, because binding an image whose fill is only in another
        // command buffer (one that may not even be submitted yet) is the cross-driver race this publication rule
        // exists to prevent (`Batch::stand_ins`).
        Batch& book = batchBook(batch);
        if (book.stand_ins[kind_index] && book.stand_ins[kind_index]->view != VK_NULL_HANDLE) {
            return TextureView{ book.stand_ins[kind_index]->view, book.stand_ins[kind_index], book.stand_ins[kind_index]->view_token };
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
        return TextureView{ book.stand_ins[kind_index]->view, book.stand_ins[kind_index], book.stand_ins[kind_index]->view_token };
    }

    /** @brief Gets one stand-in's view, or null before it exists (see StandIn). */
    VkImageView standInView(const StandInKind kind) const noexcept
    {
        const StandIn& stand_in = stand_ins[static_cast<std::size_t>(kind)];
        return stand_in.entry ? stand_in.entry->view : VK_NULL_HANDLE;
    }

    ResourceToken standInToken(const StandInKind kind) const noexcept
    {
        const StandIn& stand_in = stand_ins[static_cast<std::size_t>(kind)];
        return stand_in.entry ? stand_in.entry->view_token : ResourceToken{};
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
                           MemoryAllocator&        allocator,
                           const DeviceFacts&      facts,
                           ResourceTokens&         tokens,
                           const ContentLock::Lock& held)
{
    destroy();
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    impl->table     = &table;
    impl->device    = device;
    impl->facts     = &facts;
    impl->tokens    = &tokens;
    impl->allocator = &allocator;
    // The stand-in sampler reads the 1x1 white stand-in; it is also what an absent slot is sampled with.
    if (!impl->sampler_cache.create(table, device, facts, tokens)) {
        destroy(); // a refused stand-in sampler leaves no half-built cache behind (see the header)
        return false;
    }
    return true;
}

void ContentImages::overrideMaxSamplerCountForTest(const std::uint32_t max_samplers, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->sampler_cache.overrideMaxSamplerCountForTest(max_samplers);
}

void ContentImages::overrideSamplerMirrorClampToEdgeForTest(const bool enabled, const ContentLock::Lock& held) noexcept
{
    (void)held;
    impl->sampler_cache.overrideSamplerMirrorClampToEdgeForTest(enabled);
}

void ContentImages::setRetirement(ContentParkFn park, const ContentLock::Lock& held)
{
    (void)held;
    impl->retirement.set(std::move(park));
}

void ContentImages::destroy() noexcept
{
    // A TEARDOWN DESTROYS, IT DOES NOT PARK (see retirement): the device has idled its queue before calling this,
    // and a park recorded here would outlive the queue that would have run it.
    impl->retirement.clear();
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
            entry.destroyStaging([target = impl.get()](VkBuffer& buffer, MemorySlice& memory) { target->destroyBuffer(buffer, memory); });
        }
        impl->batches.clear();
        for (Impl::StandIn& stand_in : impl->stand_ins) {
            if (stand_in.entry) {
                impl->destroyEntry(*stand_in.entry);
            }
            stand_in = Impl::StandIn{};
        }
    }
    impl->sampler_cache.destroy();
    impl->resident_by_id.clear();
    impl->failed_textures.clear();
    impl->table              = nullptr;
    impl->device             = VK_NULL_HANDLE;
    impl->facts              = nullptr;
    impl->tokens             = nullptr;
    impl->allocator          = nullptr;
    impl->built              = 0;
    impl->uploaded_bytes     = 0;
    impl->released           = 0;
    impl->bytes_total        = 0;
    impl->pending_count_     = 0;
    impl->pending_bytes_     = 0;
    impl->stand_in_requests  = 0;
    impl->batch_books_       = 0;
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
    out.sampler_lookups   = impl->sampler_cache.lookups();
    // WHAT IS NOT PUBLISHED YET: maintained where the pending books change, so "resident" and "recorded"
    // cannot be the same number by accident and a frame's `contentNumbers()` costs O(1), not O(pending uploads).
    out.pending       = impl->pending_count_;
    out.pending_bytes = impl->pending_bytes_;
    out.batch_books   = impl->batch_books_;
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
    // A REMEMBERED UPLOAD REFUSAL GOES TOO: a host release is the explicit retry door for a revision whose upload
    // failed, so the next frame that names the texture attempts its fill again.
    for (auto failed = impl->failed_textures.begin(); failed != impl->failed_textures.end();) {
        if (failed->first.id == ref.id) {
            failed = impl->failed_textures.erase(failed);
        }
        else {
            ++failed;
        }
    }
    // EVERY REVISION OF THIS TEXTURE GOES: an announcement names the OBJECT, not one version of it (the rule
    // `StreamCache::releaseBuffers` states for a buffer), so a superseded or pending revision leaves with the
    // current one. THE IMAGES LEAVE THE TABLE NOW AND THE OBJECTS FOLLOW LATER (see ContentRetirement): the next frame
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
    // REFUSED REVISIONS ARE PART OF THE OWNERSHIP SWEEP TOO: a failed row whose texture ended or moved to a newer
    // revision nobody can ask for again leaves with no residency count to move (it never became an entry).
    for (auto failed = impl->failed_textures.begin(); failed != impl->failed_textures.end();) {
        const vn::sptr<const vn::graphics::Texture> live = failed->second.source.lock();
        if (live == nullptr || live->ref() != failed->first) {
            failed = impl->failed_textures.erase(failed);
        }
        else {
            ++failed;
        }
    }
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
    // A NORMAL DRIVER ALREADY SETTLED ITS FRAME through `endFrame`; any unproven entry still here belongs to a driver
    // that never framed, so abandon it through the same park rule before dropping the book itself.
    batchAbandoned(batch, held);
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
            // THE TEXTURE ENDED OR MOVED PAST THIS REVISION WHILE ITS COPY WAS IN FLIGHT: nothing can ask
            // for this revision again; publish nothing - its image is parked with the batch's other objects, and the
            // resident row the promotion would have replaced is this frame end's sweep's. A live source whose ref
            // moved is the same stale row the geometry stream table retires at batchCompleted.
            book.retired.push_back(std::move(entry));
            continue;
        }
        // ONE RESIDENT REVISION PER TEXTURE: the table may hold the same revision (a competitor's copy) or an earlier
        // one (the texture was edited while this copy was in flight), so the resident row is looked up by KEY OR ID -
        // a promotion replaces what the texture held rather than adding a second row for the same object. The id index
        // finds the row in O(1) instead of walking every resident texture on each first-time upload.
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
    book.destroyStaging([target = impl.get()](VkBuffer& buffer, MemorySlice& memory) { target->destroyBuffer(buffer, memory); });
    // THE REPLACED IMAGES ARE PARKED, NOT DESTROYED (see ContentRetirement): another driver's frame may have resolved the
    // view this driver replaced and still be recording, so only the entry's own share count proves nobody can sample
    // them.
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    book.retired.clear();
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
    book.parkStaging([target = impl.get()](const VkBuffer buffer, const MemorySlice memory) { target->parkBuffer(buffer, memory); });
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    book.retired.clear();
}

void ContentImages::batchRefused(const BatchId batch, const ContentLock::Lock& held) noexcept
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
    for (auto& [key, entry] : book.pending) {
        (void)key;
        if (entry != nullptr) {
            impl->removePending(entry->bytes);
        }
        impl->parkEntry(std::move(entry));
    }
    book.pending.clear();
    for (std::shared_ptr<Impl::Entry>& pending_stand_in : book.stand_ins) {
        if (pending_stand_in != nullptr) {
            impl->removePending(pending_stand_in->bytes);
            impl->parkEntry(std::move(pending_stand_in));
        }
    }
    book.stand_ins = {};
    book.destroyStaging([target = impl.get()](VkBuffer& buffer, MemorySlice& memory) { target->destroyBuffer(buffer, memory); });
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    book.retired.clear();
}

void ContentImages::batchUnproven(const BatchId batch, const ContentLock::Lock& held, ContentUploadBatches& coordinator) noexcept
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
    for (auto& [key, entry] : book.pending) {
        (void)key;
        if (entry != nullptr) {
            impl->removePending(entry->bytes);
        }
        impl->parkEntry(std::move(entry));
    }
    book.pending.clear();
    for (std::shared_ptr<Impl::Entry>& pending_stand_in : book.stand_ins) {
        if (pending_stand_in != nullptr) {
            impl->removePending(pending_stand_in->bytes);
            impl->parkEntry(std::move(pending_stand_in));
        }
    }
    book.stand_ins = {};
    if (!book.staging.empty()) {
        auto staging = std::move(book.staging);
        book.staging.clear();
        const VolkDeviceTable* table = impl->table;
        const VkDevice         device = impl->device;
        MemoryAllocator* const allocator = impl->allocator;
        coordinator.quarantine([table, device, allocator, staging = std::move(staging)]() mutable {
            for (auto& [buffer, memory] : staging) {
                detail::destroyBuffer(*table, device, *allocator, buffer, memory);
            }
        });
    }
    for (std::shared_ptr<Impl::Entry>& entry : book.retired) {
        impl->parkEntry(std::move(entry));
    }
    book.retired.clear();
}

bool ContentImages::hasPendingUploads(const BatchId batch, const ContentLock::Lock& held) const noexcept
{
    (void)held;
    // THE BATCH'S OWN BOOKS ARE THE LEDGER: a staging buffer exists from "a copy was recorded" until "that copy
    // completed", and a pending entry from the same moment until it is published - so either being non-empty means
    // this batch has recorded work that has not run yet.
    const auto found = impl->batches.find(batch);
    return found != impl->batches.end() &&
           (!found->second.empty() || found->second.stand_ins[0] != nullptr || found->second.stand_ins[1] != nullptr);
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
        return TextureView{ found->second->view, found->second, found->second->view_token };
    }
    // A REFUSED REVISION IS REMEMBERED (see FailedUpload): the next frame that samples it pays one map lookup and
    // answers the same sentence instead of rebuilding the image, memory, view and staging for another refusal.
    if (const auto failed = impl->failed_textures.find(ref); failed != impl->failed_textures.end()) {
        if (why != nullptr) {
            *why = failed->second.reason;
        }
        return {};
    }
    // A COPY THIS BATCH ALREADY RECORDED IS ITS OWN, though it is not yet anyone else's: a frame that samples one
    // texture twice must not copy it twice, and another driver must not see it before the copy is proven (see
    // batchCompleted).
    Impl::Batch& book = impl->batchBook(batch);
    if (const auto pending = book.pending.find(ref); pending != book.pending.end()) {
        return TextureView{ pending->second->view, pending->second, pending->second->view_token };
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
    // has nothing left to refuse (a mid-record failure used to destroy an image the command buffer already held a
    // barrier and copies for, and the frame then submitted that command buffer).
    vn::String reason;
    const auto remember_failure = [&]() {
        if (reason.empty()) {
            reason = vn::String(u8"vk: a material texture could not be uploaded");
        }
        impl->failed_textures.insert_or_assign(ref, Impl::FailedUpload{ texture, reason });
        if (why != nullptr) {
            *why = reason;
        }
    };
    if (!impl->createTextureImage(*texture, *entry, &reason)) {
        remember_failure();
        return {};
    }
    Impl::StagedUpload staged;
    if (!impl->prepareUpload(*texture, staged, &reason)) {
        impl->destroyEntry(*entry);
        remember_failure();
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
    return TextureView{ recorded->view, recorded, recorded->view_token };
}

VkSampler ContentImages::samplerFor(const vn::graphics::Sampler& sampler,
                                    const ContentLock::Lock&     held,
                                    vn::String*                  why,
                                    ResourceToken*               token)
{
    (void)held;
    return impl->sampler_cache.samplerFor(sampler, why, token);
}

ResourceToken ContentImages::standInSamplerToken(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->sampler_cache.tokenOf(impl->sampler_cache.standIn());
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

ResourceToken ContentImages::standInViewToken(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->standInToken(Impl::StandInKind::D2);
}

ResourceToken ContentImages::standInCubeViewToken(const ContentLock::Lock& held) const noexcept
{
    (void)held;
    return impl->standInToken(Impl::StandInKind::Cube);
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
    return impl->sampler_cache.standIn();
}

VN_BACKEND_VK_NS_END

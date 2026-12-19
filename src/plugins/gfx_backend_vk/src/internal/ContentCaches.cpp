#include <vine/backend_vk/internal/ContentCaches.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <vine/backend_vk/internal/ContentImages.hpp>
#include <vine/backend_vk/internal/ShaderCompiler.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/DrawAbi.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/LightAbi.hpp>
#include <vine/graphics/MaterialAbi.hpp>
#include <vine/graphics/PassSelection.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/imaging/PixelFormat.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using detail::alignedUp;
using detail::kDefaultUniformAlignment;
using detail::kDrawBinding;
using detail::kFullscreenSamplerBindingBase;
using detail::kLightsBinding;
using detail::kMaterialBinding;
using detail::kShadowBlockBinding;
using detail::kShadowMapBinding;
using detail::kTextureBindingBase;
using detail::kBaseColorSlot;
using detail::kTextureSlots;
using detail::vertexFormatOf;
using vn::graphics::ProgramVariant;
using vn::graphics::variantOf;

/**
 * @brief What a material texture slot requires at the frame head: its report name, transfer function and sampler kind.
 *
 * @details
 * - THE SLOT CONTRACT lives here because the frame head is where a mismatched descriptor would otherwise reach the
 *   driver: only BaseColor may carry a cube map (`allows_cube`), colour slots want sRGB formats and the three data
 *   slots linear. The head reports a violation through `vk.content.material_texture_skipped` and leaves the slot
 *   absent.
 */
struct SlotContract {
    const char* name{ "" };
    bool        wants_srgb{ false };
    bool        allows_cube{ false };
};

/**
 * @brief Gets the contract of one texture slot.
 *
 * @param slot The slot to judge.
 * @return Its report name, colour-space requirement and whether it may carry a cube map.
 */
constexpr SlotContract slotContractOf(const vn::graphics::TextureSlot slot) noexcept
{
    using vn::graphics::TextureSlot;
    switch (slot) {
    case TextureSlot::BaseColor: return { "BaseColor", true, true };
    case TextureSlot::MetallicRoughness: return { "MetallicRoughness", false, false };
    case TextureSlot::Normal: return { "Normal", false, false };
    case TextureSlot::Occlusion: return { "Occlusion", false, false };
    case TextureSlot::Emissive: return { "Emissive", true, false };
    }
    return {};
}

/**
 * @brief Which usage one buffer kind is uploaded for: a `float` buffer is read as vertex/instance data, a
 *        `std::uint32_t` buffer as indices.
 *
 * @details
 * - THE ELEMENT TYPE IS THE ONLY THING THAT DECIDES, so it is the only place it is decided. A `Buffer<float>` can never
 *   be an index stream (`Primitive::IndexSpan` is a `BufferSlice<std::uint32_t>`) and a `Buffer<std::uint32_t>` can
 *   never be a channel or an instance stream (`AttributeChannel`, `BufferSlice<float>`), so a `usage` parameter would be
 *   a second answer to a question the signature already answers (`G1` / `G4`).
 * - VULKAN DECIDES THIS AT CREATION ONLY, which is why it can never be ORed in later: one buffer is one entry, built for
 *   one usage.
 */
template <typename T>
struct StreamUsage;

template <>
struct StreamUsage<float> {
    static constexpr VkBufferUsageFlags value = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
};

template <>
struct StreamUsage<std::uint32_t> {
    static constexpr VkBufferUsageFlags value = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
};

/**
 * @brief Uploads @p texture and publishes its view into @p binding, borrowing the entry for the frame.
 *
 * @details
 * - THE ONE UPLOAD-TO-SLOT STEP both a material slot and an imported full-screen input take: a served view becomes
 *   the binding's `view` and sets its presence bit, and the entry is borrowed for the frame's life so a release that
 *   lands while the frame records parks the image instead of destroying what the command buffer samples.
 *
 * @param images   The image cache that serves the view.
 * @param texture  The texture to upload or find resident.
 * @param commands The frame's command buffer.
 * @param batch    The driver recording the upload (see ContentImages::BatchId).
 * @param binding  Receives the view and presence bit on success (untouched on failure).
 * @param builds   This frame's book (the entry is borrowed for its life).
 * @param tally    Receives the barriers the upload recorded, or null.
 * @param why      Receives the reason when no view is served, or null to ignore.
 * @return true when the view was assigned.
 */
[[nodiscard]] bool bindUploadedTexture(ContentImages&                         images,
                                       const vn::sptr<const vn::graphics::Texture>& texture,
                                       const VkCommandBuffer                      commands,
                                       const ContentImages::BatchId batch,
                                       FrameHead::SlotBinding&      binding,
                                       ContentCaches::FrameBuilds&  builds,
                                       RecordingTally*              tally,
                                       vn::String*                  why)
{
    const ContentImages::TextureView image = images.viewFor(texture, commands, batch, why, tally);
    if (image.view == VK_NULL_HANDLE) {
        return false;
    }
    binding.view    = image.view;
    binding.present = true;
    builds.borrow(image.owner);
    return true;
}

/**
 * @brief Resolves an authored @p sampler into @p binding, keeping the default sampler and reporting when it is refused.
 *
 * @details
 * - A REFUSED SAMPLER REPLACES ONLY THE READ STATE: the slot keeps its view and presence bit, and the refusal carries
 *   its own code (the slot is not skipped).
 *
 * @param images  The image cache that builds the sampler.
 * @param sampler The authored read state.
 * @param binding Receives the resolved sampler on success; otherwise keeps the default.
 * @param refusal Receives the refusal when the sampler cannot be built.
 */
void applySlotSampler(ContentImages&               images,
                      const vn::graphics::Sampler& sampler,
                      FrameHead::SlotBinding&      binding,
                      ContentRefusal&              refusal)
{
    vn::String      sampler_why;
    const VkSampler authored = images.samplerFor(sampler, &sampler_why);
    if (authored != VK_NULL_HANDLE) {
        binding.sampler = authored;
    }
    else if (!sampler_why.empty()) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::SamplerSkipped),
                       std::move(sampler_why));
    }
}

} // namespace

struct ContentCaches::Impl {
    /**
     * @brief ONE LOCK FOR THE WHOLE CACHE (`G10`): the tables are edited at a frame head or by a host verb, never on the
     *        recording path - `Lock` (see the header) is the proof a caller holds it.
     *
     * @details
     * - IT GUARDS THE TABLES, THE BOOKS, THE SHARED LAYOUTS' LIFETIME AND THE IMAGE CACHE'S TABLES. The immutable
     *   projections (`table()`, the layouts, the line width) are set by `create` and read without it: they never change
     *   while the device is up, and the recording path reads them on every draw.
     * - THE COUNTERS ARE ATOMIC SO READING THEM DOES NOT NEED THE LOCK: a test asks `lockAcquisitions()` while no frame
     *   is in flight, and the number must not change the mechanism it measures. `waits` is counted the way the frame
     *   gate counts its own (try the lock, count a failure, then block), so "a steady frame never waited" is measured
     *   identically at both places.
     */
    mutable std::mutex          lock{};
    std::atomic<std::uint64_t>  acquisitions{ 0 };
    std::atomic<std::uint64_t>  waits{ 0 };

    /**
     * @brief The program cache's key: one TEXT's IDENTITY (see `ContentRef`) under one VARIANT.
     *
     * @details
     * - THE IDENTITY, NOT THE ADDRESS (`G1` / `G4`): `ShaderProgramDescription::ref()` is `(program id, revision)`, which
     *   the registry never hands out twice, so a text that lived at a recycled address is a DIFFERENT key instead of a
     *   row every lookup has to re-validate. The entry keeps only the lease that says when the text ended.
     */
    struct ProgramKey {
        vn::graphics::ContentRef program{};
        std::uint32_t            variant{ 0 }; // see ProgramVariant::bits

        /**
         * @brief Compares two keys (everything the cache distinguishes).
         *
         * @param other Key to compare against.
         * @return true when both name the same text under the same variant.
         */
        bool operator==(const ProgramKey& other) const noexcept
        {
            return program == other.program && variant == other.variant;
        }
    };

    /**
     * @brief The hash a program cache needs (the ref's two halves and the variant, mixed once).
     */
    struct ProgramKeyHash {
        /**
         * @brief Hashes @p key.
         *
         * @param key The key to hash.
         * @return A stable hash of the triple.
         */
        std::size_t operator()(const ProgramKey& key) const noexcept
        {
            return std::hash<vn::graphics::ContentRef>{}(key.program) ^ (static_cast<std::size_t>(key.variant) << 4U);
        }
    };

    /**
     * @brief What one pipeline is built for: THE PORTABLE IDENTITY, and no state at all.
     *
     * @details
     * - COMPOSITION IS THE POINT (`G1`). @ref identity is `vn::graphics::PipelineKey` - the seam's key - so a field
     *   added to the shared key is part of this key automatically.
     * - NO STATE IS IN IT. Cull, polygon mode, depth test/write/compare and blend are DYNAMIC (`VK_EXT_extended_dynamic_state`
     *   and `_state3`, which this backend now requires - see the device requirements in `Device::initialize`), so a
     *   state change is a command on the recording path and never a compile. That is what `T54` bought and
     *   `ADR-2026-11-23` D4 states: one pipeline serves a filled and a wireframe draw of the same program.
     * - THE FIELDS THIS BACKEND LEAVES AT ZERO are the ones its FIXED descriptor-set layouts do not depend on
     *   (`depth_sampleable`, `sampled_color_count`, `sampled_depth_count`): it builds one set layout for content and
     *   one for the full-screen ABI, so those counts cannot split an identity.
     * - THE VERTEX LAYOUT IS `identity.vertex_layout` AND NOTHING ELSE: one slot per declared attribute, IN THE
     *   ORDER `planCommand` hands the streams to `vkCmdBindVertexBuffers` (binding N is slot N).
     */
    struct ContentPipelineKey {
        vn::graphics::PipelineKey identity{};

        /**
         * @brief Compares two keys (the pipeline cache's identity).
         *
         * @param other Key to compare against.
         * @return true when the identities agree.
         */
        bool operator==(const ContentPipelineKey& other) const noexcept
        {
            return identity == other.identity;
        }
    };

    /** @brief Hashes a ContentPipelineKey over exactly the fields its equality reads. */
    struct ContentPipelineKeyHash {
        /**
         * @brief Hashes @p key.
         *
         * @param key The key to hash.
         * @return A stable hash of the portable identity.
         */
        std::size_t operator()(const ContentPipelineKey& key) const noexcept
        {
            return vn::graphics::PipelineKeyHash{}(key.identity);
        }
    };

    const VolkDeviceTable*          table{ nullptr };
    /// The table `table()` answers before `create` (and after `destroy`): no entry point is a valid answer, a null
    /// dereference is not.
    VolkDeviceTable                 empty_table{};
    VkDevice                        device{ VK_NULL_HANDLE };

    /// The widest line the device accepts, in pixels (see setLineWidthLimit): the number every `vkCmdSetLineWidth` in
    /// this recorder is clamped to, and the same one the capabilities report as `max_line_width`.
    float max_line_width{ 1.0F };
    /// The device's memory pool (borrowed: the device owns it and outlives this recorder).
    MemoryAllocator*                allocator{ nullptr };
    std::uint32_t                   uniform_alignment{ kDefaultUniformAlignment };

    /**
     * @brief What the device does with an object a frame may still name (see ContentImages::ParkFn).
     *
     * @details
     * - EMPTY DESTROYS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has been
     *   submitted, and during `shutdown` the device has already idled its queue and flushed it.
     */
    ContentImages::ParkFn park{};

    /// The set layouts and pipeline layouts the two ABIs use: the content pair (set 0 material/slots/lights, set 1
    /// draw) and the full-screen set (the source's attachments at 0..N-1, lights at 6).
    VkDescriptorSetLayout content_set_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout draw_set_layout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout fullscreen_set_layout{ VK_NULL_HANDLE };
    VkPipelineLayout      content_pipeline_layout{ VK_NULL_HANDLE };
    VkPipelineLayout      fullscreen_pipeline_layout{ VK_NULL_HANDLE };
    /**
     * @brief The session's pipeline cache (see create).
     *
     * @details
     * - WHY IT EXISTS AT ALL: the recorder already keeps the pipelines it built, so this buys little WITHIN one session -
     *   what it buys is the driver's own deduplication and the place a serialised blob would go. The industry rule is
     *   "always create one"; persisting it to disk (keyed by driver and device) is the half that pays on cold start
     *   and is registered as backlog T44.
     */
    VkPipelineCache pipeline_cache{ VK_NULL_HANDLE };

    /// The engine's full-screen vertex stage (the fragment stage of a full-screen draw is the draw's own program).
    vn::sptr<const vn::graphics::ShaderProgramDescription> fullscreen_vertex{};
    /// The sampled images and samplers the material slots read.
    ContentImages images{};

    std::unordered_map<ProgramKey, ProgramEntry, ProgramKeyHash>                     programs;
    /// One entry per geometry IDENTITY (`ContentRef`: the geometry's id and the revision its shape was read at); the
    /// entry NAMES the description it was built from (a lease, see GeometryEntry / C8).
    using GeometryTable = std::unordered_map<vn::graphics::ContentRef, std::shared_ptr<GeometryEntry>>;
    GeometryTable geometries;
    /**
     * @brief THE UPLOADED BYTES: one entry per `(Buffer, revision)`, shared by every reader of them.
     *
     * @details
     * - ONE TABLE, ONE UPLOAD PATH (`G1` / `G6`). A vertex channel, a primitive's indices and an instance matrix list
     *   all read bytes somebody had to copy; this is the one place those copies live, and `ensureStream` is the one
     *   place they are made. A shape edit then uploads exactly the buffers whose identity moved, and two geometries
     *   reading one arena share one copy.
     * - THE ENTRY NAMES ITS KEY, IT DOES NOT HOLD IT (`StreamEntry`): the row holds a lease of the buffer, so the
     *   allocator CAN hand the address to a later `Buffer` - and every lookup validates the lease before serving a row
     *   (`C8`), which is what keeps a predecessor's bytes off the new object. Naming instead of holding leaves an
     *   obligation behind: nothing keeps the host's bytes alive for the table, so an entry whose buffer ended - or
     *   moved past its revision - must END (`sweepUnheldStreams`).
     * - NO ADMISSION TABLE OF ITS OWN (`G8`). A stream is built inside a geometry build, and the geometry key is
     *   already admitted by `ResidencyClaims`; a second geometry reading the same buffer in the same frame finds the
     *   key absent at worst twice, uploads identical bytes twice, and the table keeps the second (`insert_or_assign`
     *   semantics of `emplace` on a miss is enough: equal keys mean equal bytes, so nothing can disagree).
     */
    using StreamTable = std::unordered_map<StreamKey, std::shared_ptr<StreamEntry>, StreamKeyHash>;
    StreamTable streams;

    /// The built pipelines, as SHARED HANDLES (see PipelineHandle): a frame that resolved one keeps it alive.
    std::unordered_map<ContentPipelineKey, std::shared_ptr<PipelineHandle>, ContentPipelineKeyHash> pipelines;

    /**
     * @brief THE PROGRAM HALF OF THE FRAME-END SWEEP'S WORKING SET: the identities whose last holder went.
     *
     * @details
     * - THE IDENTITY IS THE KEY, so the row that says "nobody holds this text any more" already carries what the
     *   withdrawal needs (see `ProgramKey`): no second copy of the description's identity travels beside it, and the
     *   withdrawal never reads the value that has ended.
     * - IT IS REUSED between frame ends, so the sweep allocates nothing on a steady frame (`sweepUnheldPrograms`).
     */
    std::vector<vn::graphics::ContentRef> ended_programs{};
    /**
     * @brief WHO MAY BUILD a geometry: the device table two frame drivers share (F4, see `ResidencyClaims`).
     *
     * @details
     * - IT AGREES WITH @c geometries AT ALL TIMES: an entry exists there while its key is `Resident` (published), and
     *   a key leaves the table when its entry does (`releaseGeometry` forgets, `destroyAll` clears). The map stays the
     *   TRUTH - a table that names a key this map does not hold is repaired, never trusted (see `ensureGeometry`).
     * - ITS OWN LOCK, SO THE ADMISSION DOES NOT NEED THIS CACHE'S: a competitor asks before it needs the tables. The
     *   order is always cache-lock-then-table-lock (see the class note).
     */
    ResidencyClaims                                                                 residence;
    /// How many pipelines were CREATED (a resize must leave this unmoved; see pipelinesCreated).
    std::uint64_t created_{ 0 };

    /// M6's books (see Progress): cumulative builds and releases; the live totals are counted from the tables, so a
    /// hole a release left is never reported as resident.
    std::uint64_t stream_builds_{ 0 };
    std::uint64_t stream_bytes_{ 0 };
    std::uint64_t stream_releases_{ 0 };
    std::uint64_t program_builds_{ 0 };
    std::uint64_t pipeline_releases_{ 0 };
    /// Pipelines the driver reported as served from the cache (see setCreationFeedback): the persisted cache's witness.
    std::uint64_t cache_hits_{ 0 };
    /// Whether this device answers pipeline creation feedback (see setCreationFeedback).
    bool          creation_feedback{ false };
    /// Whether the driver refused the cache handed to it (see pipelineCachePreloadRefused).
    bool          preload_refused_{ false };
    /// Whether a cache was handed to the driver at all (see pipelineCachePreloadHanded).
    bool          preload_handed_{ false };

    [[nodiscard]] bool createHostBuffer(const VkDeviceSize size,
                                        const VkBufferUsageFlags usage,
                                        VkBuffer&                buffer,
                                        MemorySlice&             memory) const
    {
        return detail::createHostBuffer(*table, device, *allocator, size, usage, buffer, memory);
    }

    void destroyBuffer(VkBuffer& buffer, MemorySlice& memory) const noexcept
    {
        detail::destroyBuffer(*table, device, *allocator, buffer, memory);
    }

    /**
     * @brief Runs @p destroy now, or parks it with the device until no submitted frame can still name the object.
     *
     * @details
     * - THE DEVICE DECIDES *WHEN*; THIS RECORDER ONLY SAYS *WHAT*. A released entry leaves the table immediately, so
     *   the residency numbers keep answering the question they are asked ("is this content resident?"), while the
     *   Vulkan objects behind it live until the device's completion watermark has passed the frame that could still
     *   read them.
     * - WITHOUT A QUEUE IT RUNS AT ONCE, which is correct at both ends of a session: before `initialize` nothing has
     *   been submitted, and during `shutdown` the device has already idled its queue and flushed it (see
     *   Device::shutdown).
     *
     * @param named   The entry whose objects @p destroy will release (the park's share probe; empty = nobody else can
     *                hold it - a frame-owned copy, say).
     * @param destroy What to run when the object may go. It keeps the entry alive, which is what the probe counts.
     */
    void releaseLater(std::weak_ptr<const void> named, std::function<void()> destroy)
    {
        if (park) {
            park(std::move(named), std::move(destroy));
            return;
        }
        destroy();
    }

    /**
     * @brief Creates a buffer and copies @p bytes into it (host-visible coherent memory).
     *
     * @param bytes  Bytes to upload (must be non-empty).
     * @param usage  Buffer usage flags.
     * @param buffer Receives the buffer.
     * @param memory Receives the pool range the buffer is bound into.
     * @return true when the bytes are in the buffer.
     */
    [[nodiscard]] bool upload(std::span<const std::byte> bytes, VkBufferUsageFlags usage, VkBuffer& buffer, MemorySlice& memory) const
    {
        if (bytes.empty()) {
            return false;
        }
        if (!createHostBuffer(static_cast<VkDeviceSize>(bytes.size()), usage, buffer, memory)) {
            return false;
        }
        // THE POOL'S MAPPING IS PERSISTENT (see MemoryAllocator::map): coherent memory needs no flush, so the bytes are
        // written and forgotten instead of mapped and unmapped around one memcpy.
        void* const mapped = allocator->map(memory);
        if (mapped == nullptr) {
            destroyBuffer(buffer, memory);
            return false;
        }
        std::memcpy(mapped, bytes.data(), bytes.size());
        return true;
    }

    /**
     * @brief Gets the upload of @p source's bytes at its current revision, copying the WHOLE buffer in on a miss.
     *
     * @details
     * - ONE UPLOAD PER `(source, revision)`, SHARED BY EVERY READER (`T74`): the key is the buffer's identity (see
     *   `StreamKey`), so two channels slicing one arena, two geometries reading one buffer, or a buffer read again at
     *   the same revision all alias ONE `VkBuffer`. A shape edit therefore uploads exactly the buffers whose identity
     *   moved, and it is returned to every caller that asks for the same bytes.
     * - ONE OBSERVATION, MADE HERE: the revision is read BEFORE the bytes (`Buffer`'s publish rule), and this function
     *   is the only writer of a `StreamEntry` (C1) - the bytes are immutable for the key's life.
     * - AN EMPTY BUFFER NAMES NOTHING and answers null without creating an entry: whether "no bytes yet" is a hole (a
     *   channel segment the host has not filled) or a refusal (an instance list with no transforms) is the READER's
     *   decision, and it is the only one that can state it.
     * - A REFUSED UPLOAD IS REMEMBERED (@c StreamEntry::failed) at the revision it failed at, so a broken upload costs
     *   one allocation attempt, one copy and one report - not one per frame (`G11`, review 19 `Z13`). A new revision is
     *   new bytes and therefore a new key: it retries.
     *
     * @param source The buffer whose bytes are read (its share is taken when an entry is created).
     * @return The shared upload, or null when there are no bytes or the bytes could not be uploaded.
     */
    template <typename T>
    [[nodiscard]] std::shared_ptr<const StreamEntry> ensureStream(const vn::sptr<const vn::Buffer<T>>& source)
    {
        if (source == nullptr) {
            return nullptr;
        }
        const StreamKey                  key   = streamKeyOf(source.get()); // the revision BEFORE the bytes (see Buffer)
        const std::span<const std::byte> bytes = source->bytes();
        if (bytes.empty()) {
            return nullptr;
        }
        const auto found = streams.find(key);
        if (found != streams.end()) {
            if (found->second == nullptr || found->second->sourceIsStale()) {
                // A STALE ROW: the buffer it named ended (or moved past its revision), and another object may now be
                // allocated at the same address - so the bytes leave before this key is filed again (see StreamEntry).
                (void)withdrawStream(found);
            }
            else {
                return found->second->failed ? nullptr : found->second;
            }
        }
        // THE ENTRY IS PUBLISHED EVEN WHEN THE UPLOAD FAILS: remembering the refusal is what makes the next frame pay
        // nothing, and `failed` is what keeps it from being handed to a reader.
        auto entry          = std::make_shared<StreamEntry>();
        entry->source       = vn::wptr<const vn::Buffer<T>>(source);
        entry->source_address = source.get();
        entry->revision     = key.revision;
        if (!upload(bytes, StreamUsage<T>::value, entry->buffer, entry->memory)) {
            entry->failed = true;
            streams.emplace(key, std::move(entry));
            return nullptr;
        }
        entry->bytes = static_cast<std::uint64_t>(bytes.size());
        ++stream_builds_;
        stream_bytes_ += entry->bytes;
        const std::shared_ptr<StreamEntry> published = std::move(entry);
        streams.emplace(key, published);
        return published;
    }

    /**
     * @brief Ends ONE uploaded stream: the table's entry leaves now, its VkBuffer follows when the device says it may.
     *
     * @details
     * - TWO TRIGGERS, ONE BODY: a host's announcement (`releaseStreams`) and the staleness sweep
     *   (`sweepUnheldStreams`) both say "this entry is not ours to keep", so both run this - a second withdrawal body
     *   would be a second answer to when an entry ends.
     * - THE PARK STILL NAMES THE ENTRY. A frame that resolved a geometry binds this `StreamEntry` through it, and a
     *   submitted command buffer may still read the VkBuffer; the parked act's own share is what the park's
     *   `use_count` probe counts, so the entry has to travel with it.
     *
     * @param entry The table iterator for the entry this withdraws (erased by this call).
     * @return true when a live stream was withdrawn; false when the entry held no uploaded buffer.
     */
    bool withdrawStream(StreamTable::iterator entry)
    {
        const std::shared_ptr<StreamEntry> doomed = std::move(entry->second);
        streams.erase(entry);
        if (doomed == nullptr || doomed->buffer == VK_NULL_HANDLE) {
            return false;
        }
        ++stream_releases_;
        const std::weak_ptr<const void> named = doomed;
        releaseLater(named, [target = this, entry = std::move(doomed)]() { target->destroyBuffer(entry->buffer, entry->memory); });
        return true;
    }

    /**
     * @brief Re-points at a hole every binding whose upload @p stale accepts, by PUBLISHING a replacement entry.
     *
     * @details
     * - COPY-ON-WRITE, NEVER IN PLACE (see `GeometryEntry`): a frame of another driver records from the entry it resolved
     *   at its head, so a binding changes only by publishing a new entry and letting the old one live until every frame
     *   that named it has ended.
     * - ONE BODY FOR BOTH CALLERS (`G6`): a host's announcement clears the bindings of ONE buffer (`dropUploads`), and
     *   the frame-end sweep clears the bindings of an upload whose bytes can no longer be asked for
     *   (`sweepUnheldStreams`). Both say "this upload is nobody's to read any more", so both run this.
     * - A CLEARED BINDING IS A HOLE, and `bindingsCurrent` is false for it, so the next frame that needs the bytes
     *   resolves - and uploads - them again (see `republish`).
     *
     * @param stale Answers whether one binding's upload is one of those leaving.
     */
    template <typename Stale>
    void clearBindings(Stale&& stale)
    {
        for (auto& [description, entry] : geometries) {
            (void)description;
            const auto names = [&stale](const auto& binding) { return binding.upload != nullptr && stale(binding.upload); };
            const bool binds =
                std::any_of(entry->streams.begin(), entry->streams.end(), names) || std::any_of(entry->indices.begin(), entry->indices.end(), names);
            if (!binds) {
                continue;
            }
            auto replacement = std::make_shared<GeometryEntry>(*entry);
            for (ChannelBinding& binding : replacement->streams) {
                if (names(binding)) {
                    binding = ChannelBinding{}; // a hole: the next frame that needs it uploads once (see fillStreams)
                }
            }
            for (IndexBinding& binding : replacement->indices) {
                if (names(binding)) {
                    binding = IndexBinding{}; // the same hole, on the index side
                }
            }
            entry = std::move(replacement);
        }
    }

    /**
     * @brief Ends every uploaded stream whose bytes cannot be asked for any more, and clears the bindings that name it.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE BYTES (`G1`): `StreamEntry::sourceIsStale` - the buffer ended, or it moved past this
     *   entry's revision. A binding that still names such an entry can only read the PREVIOUS revision, and every lookup
     *   refuses it too (`bindingsCurrent` re-resolves it on the next draw), so it is not a reader of these bytes: the
     *   sweep clears it copy-on-write and ends the entry in the SAME frame end. That is what makes a host that edits a
     *   buffer and never draws the geometry again leave no VkBuffer behind.
     * - A REFCOUNT IS NOT A LIVENESS ANSWER (review 43 `F1`): the entry holds a LEASE of the buffer (`StreamEntry`), not
     *   a share, so the host dropping its own bytes is visible here. What the entry's share count still answers is "does
     *   a FRAME name this entry" - and withdrawing parks the VkBuffer behind exactly that share (`withdrawStream`), so
     *   the frame that resolved these bytes keeps them until its watermark passes.
     * - WHY THE CACHE MUST ASK AT ALL: without this sweep an entry would keep a VkBuffer for the session's life once
     *   the host was done with the bytes. The announcement (`releaseContent(Buffer)`, `releaseContent(Geometry)`)
     *   ends an entry at once and remains how a host that KEEPS the buffer says "not resident"; this is the arm for
     *   the host that dropped it or moved it on - the shape of a host that rebuilds one every frame, and has no verb to
     *   announce.
     * - WHERE: a frame's end, once, AFTER the geometry sweep (`ContentCaches::endFrame`): withdrawing a geometry entry
     *   drops its bindings, which is what lets an upload whose only reader left be collected in the same frame end.
     * - WHAT IT DOES NOT COVER: this backend's OTHER tables, each of which has its own sweep for its own key (a
     *   geometry entry holds its shape, a program entry its revision, an image entry its texture).
     */
    void sweepUnheldStreams()
    {
        for (auto entry = streams.begin(); entry != streams.end();) {
            auto next = entry;
            ++next;
            const std::shared_ptr<StreamEntry>& upload = entry->second;
            if (upload != nullptr && upload->sourceIsStale()) {
                // THE READERS FIRST, THE TABLE SECOND (the order `dropUploads` states): a binding that names these bytes
                // would otherwise keep the entry alive forever - the park waits on every share, and a geometry that is
                // never drawn again would never re-resolve it.
                const std::shared_ptr<const StreamEntry> doomed = upload;
                clearBindings([&doomed](const std::shared_ptr<const StreamEntry>& named) { return named == doomed; });
                (void)withdrawStream(entry);
            }
            entry = next;
        }
    }

    /**
     * @brief Drops every upload of @p buffer: the entries leave now and every reader is re-pointed at a hole.
     *
     * @details
     * - THE READERS FIRST, THE TABLE SECOND - AND THAT ORDER IS THE LIFETIME RULE (see `GeometryEntry`): a frame of
     *   another driver records from the entry it resolved at its head, so an entry that binds these bytes is REPLACED -
     *   the old object keeps the uploads it named alive through that frame - and only then may the table forget them.
     * - EVERY REVISION GOES: an announcement names the OBJECT, not one version of it, so a refused or superseded
     *   entry for the same buffer leaves too (which is also what lets the next frame try the bytes again).
     * - THE CALLER OWNS THE LOCK and decides what else the announcement means; both `releaseContent(Buffer)` and
     *   `releaseContent(Geometry)` reach this, because in both cases the host named BYTES.
     *
     * @param buffer The buffer's identity (see `StreamKey`).
     * @return Uploaded streams dropped (0 when no upload read it - already released).
     */
    std::size_t dropUploads(const void* buffer)
    {
        clearBindings([buffer](const std::shared_ptr<const StreamEntry>& upload) { return upload->sourceAddress() == buffer; });
        std::size_t dropped = 0;
        for (auto it = streams.begin(); it != streams.end();) {
            auto next = it;
            ++next;
            if (it->second != nullptr && it->second->sourceAddress() == buffer && withdrawStream(it)) {
                ++dropped;
            }
            it = next;
        }
        return dropped;
    }

    /**
     * @brief Resolves an INSTANCE stream: the per-instance model matrices a command reads at locations 12-15.
     *
     * @details
     * - IT IS ONE MORE READER OF UPLOADED BYTES (`StreamEntry`), not a second mechanism (`G1` / `G6`): its key is
     *   already `(buffer, revision)`, its bytes are already the WHOLE buffer, and `first_instance` / `instance_count`
     *   are DRAW arguments - so one upload serves every draw that reads the buffer. The table it used to have stated the
     *   same rule a second time, and `T74` is the report that the other two readers needed exactly that rule.
     * - AN EMPTY TRANSFORM LIST IS A REFUSAL, NOT A HOLE: a command that says "draw instanced" and carries no matrix
     *   cannot be drawn, while an empty CHANNEL is a segment the host has not filled yet (see `fillStreams`).
     * - A REFUSED UPLOAD IS REMEMBERED BY `ensureStream` at the revision it failed at (`G11`, review 19 `Z13`), so a
     *   broken stream costs one allocation attempt and one report per revision rather than one per frame.
     *
     * @param transforms The instance segment the command reads (its buffer is not null: only an instanced command
     *                   reaches this, see `planCommand`).
     * @param why        Receives the reason when the bytes could not be uploaded.
     * @return The shared upload, or null when it could not be built.
     */
    [[nodiscard]] std::shared_ptr<const StreamEntry> resolveInstanceStream(const vn::BufferSlice<float>& transforms, vn::String& why)
    {
        if (transforms.values == nullptr || transforms.values->empty()) {
            why = vn::String(u8"vk: an instance stream carries no transforms");
            return nullptr;
        }
        const std::shared_ptr<const StreamEntry> upload = ensureStream(transforms.values);
        if (upload == nullptr) {
            why = vn::String(u8"vk: an instance stream could not be uploaded");
        }
        return upload;
    }

    /**
     * @brief Withdraws ONE geometry entry: the table's share leaves now, and the uploads it named are the stream
     *        sweep's business.
     *
     * @details
     * - TWO TRIGGERS, ONE BODY: the host's announcement (`ContentCaches::releaseGeometry`) and the frame-end sweep that
     *   ends an entry whose SHAPE nobody but this cache names (`sweepUnheldGeometries`) - the division
     *   `withdrawStream` states for the same reason, because a second withdrawal body would be a second answer to when
     *   an entry ends.
     * - THE CLAIM IS FORGOTTEN FIRST, so after the withdrawal the table agrees with this cache (F4): a claim still in
     *   flight over the key becomes STALE and cannot resurrect what nobody names any more (see
     *   `ResidencyClaims::forget`), and the next frame finds `Absent` instead of a key this map does not hold.
     * - NOTHING IS PARKED, BECAUSE THIS ENTRY OWNS NO VULKAN OBJECT (`GeometryEntry`): it holds shares of uploads that
     *   live in their own table, so a frame that resolved it keeps exactly what it resolved, and the bytes leave only
     *   when the stream sweep finds them unheld - which can be this same frame end.
     *
     * @param entry The table iterator for the entry this withdraws (erased by this call).
     */
    void withdrawGeometry(GeometryTable::iterator entry)
    {
        (void)residence.forget(entry->first);
        geometries.erase(entry);
    }

    /**
     * @brief Ends every geometry entry whose SHAPE this cache is the last holder of.
     *
     * @details
     * - WHAT SAYS "NOBODY CAN ASK FOR THESE BYTES AGAIN": the description's own lease. A geometry holds the value for
     *   the revision it is ON (`Geometry::description()` caches exactly one), a frame that is still recording holds
     *   whatever its commands were built with, and a collection memo or a host-held command list holds whatever it may
     *   draw again - so when the value ends, nothing can ever name its key again. The row does NOT hold the value (see
     *   `GeometryEntry`), which is what makes the end observable at all.
     * - WHY THE TABLE HAS TO ASK. A SHAPE REVISION IS A NEW IDENTITY (`Geometry::bumpRevision` -> a new description),
     *   and `releaseContent(Geometry)` can only name the CURRENT one - the superseded description is unreachable from
     *   the host, so without this sweep every regeneration keeps one entry's streams for the session's life. The in-tree
     *   host that does this is `FpsOverlay::writePattern` (a fresh positions buffer plus `bumpRevision()` per published
     *   rate).
     * - WHAT IT DOES NOT COVER: culling or hiding. Those do not move the revision, so the geometry still holds its
     *   description and the entry stays - which is F27 / F28's promise (becoming visible again retransmits nothing).
     * - WHERE: a frame's end, once, BEFORE the stream sweep (`ContentCaches::endFrame`): dropping this entry drops its
     *   bindings, which is what lets an upload whose only reader left be collected in the same frame end. The cost is
     *   O(#resident entries) - one lease read per entry, never a walk over content rows (the criterion `I4` states).
     *
     * @return How many entries were withdrawn.
     */
    std::uint32_t sweepUnheldGeometries()
    {
        std::uint32_t withdrawn = 0;
        for (auto entry = geometries.begin(); entry != geometries.end();) {
            auto next = entry;
            ++next;
            // THE HANDLE IS THE WHOLE PROBE (see the note above): the table stores a share per key, never a null one.
            if (entry->second->source.expired()) {
                withdrawGeometry(entry);
                ++withdrawn;
            }
            entry = next;
        }
        return withdrawn;
    }

    /**
     * @brief Withdraws ONE program revision: every compiled variant's modules and every pipeline built for it.
     *
     * @details
     * - THE PIPELINES GO FIRST: they are keyed by the program's IDENTITY AND REVISION (see `ContentPipelineKey`), so once
     *   the entries are gone they could never be looked up again - keeping them alive would be a leak nothing can name.
     * - ONE TEXT MAY BE SEVERAL VARIANTS (see `ProgramVariant`), so the entry count is what says how many compiles this
     *   description had; every one of them goes.
     * - THE OBJECTS ARE PARKED behind their own shares (see `releaseLater`): a submitted frame may still be drawing with
     *   the pipelines this withdrew, and a recording frame may hold the share it resolved. The shader modules are named
     *   by no command buffer once their pipelines exist, so they need no share of their own.
     *
     * @param program The identity to withdraw (its pipelines and every variant compiled from it).
     * @return How many entries and pipelines were dropped.
     */
    std::size_t withdrawProgram(const vn::graphics::ContentRef& program)
    {
        std::size_t dropped = 0;
        std::vector<std::shared_ptr<PipelineHandle>> doomed_pipelines;
        std::vector<VkShaderModule>                  modules;
        for (auto it = pipelines.begin(); it != pipelines.end();) {
            if (!(it->first.identity.program == program)) {
                ++it;
                continue;
            }
            doomed_pipelines.push_back(std::move(it->second));
            it = pipelines.erase(it);
            ++pipeline_releases_;
            ++dropped;
        }
        for (auto it = programs.begin(); it != programs.end();) {
            if (!(it->first.program == program)) {
                ++it;
                continue;
            }
            if (it->second.vertex != VK_NULL_HANDLE) {
                modules.push_back(it->second.vertex);
            }
            if (it->second.fragment != VK_NULL_HANDLE) {
                modules.push_back(it->second.fragment);
            }
            it = programs.erase(it);
            ++dropped;
        }
        for (std::shared_ptr<PipelineHandle>& handle : doomed_pipelines) {
            const std::shared_ptr<PipelineHandle> doomed = std::move(handle);
            const std::weak_ptr<const void>       named  = doomed;
            releaseLater(named, [table = table, device = device, doomed]() {
                if (doomed->pipeline != VK_NULL_HANDLE) {
                    table->vkDestroyPipeline(device, doomed->pipeline, nullptr);
                    doomed->pipeline = VK_NULL_HANDLE;
                }
            });
        }
        if (!modules.empty()) {
            releaseLater(std::weak_ptr<const void>{}, [table = table, device = device, modules = std::move(modules)]() {
                for (const VkShaderModule module : modules) {
                    table->vkDestroyShaderModule(device, module, nullptr);
                }
            });
        }
        return dropped;
    }

    /**
     * @brief Ends every program revision this cache is the last holder of - the program half of `sweepUnheldGeometries`.
     *
     * @details
     * - WHAT IT ENDS: a program whose last non-cache holder went (the `ShaderProgram` object was destroyed, or nobody
     *   describes it any more) and, with it, every pipeline compiled for that revision - the residue `review 6` left
     *   behind ("the old halves wait until the program or the layout disappears as well"; now the program's own
     *   disappearance is enough for its variants).
     * - THE LEASE, NOT A CENSUS (see `ProgramEntry`): one row's empty lease says this revision is nobody's, and every
     *   variant row for it goes with the same withdrawal - the key carries the identity, so the withdrawal reads
     *   nothing off the value that ended.
     * - WHERE AND WHY IT COSTS O(#resident entries): the frame's end, next to the other two sweeps
     *   (`ContentCaches::endFrame`), and the working vector is reused so a steady frame allocates nothing.
     *
     * @return How many entries and pipelines were withdrawn.
     */
    std::size_t sweepUnheldPrograms()
    {
        ended_programs.clear();
        for (const auto& [key, entry] : programs) {
            if (!entry.source.expired()) {
                continue; // somebody still holds this text: its compiled halves are in use
            }
            if (std::find(ended_programs.begin(), ended_programs.end(), key.program) == ended_programs.end()) {
                ended_programs.push_back(key.program);
            }
        }
        std::size_t withdrawn = 0;
        for (const vn::graphics::ContentRef& identity : ended_programs) {
            withdrawn += withdrawProgram(identity);
        }
        return withdrawn;
    }

    /**
     * @brief Gets (or compiles) one program text under one VARIANT.
     *
     * @details
     * - THE TEXT IS ONE THING; WHAT IT MEANS IS THE VARIANT (see ProgramVariant). A cache that keyed only the text
     *   would answer the textured variant with the untextured compile - the exact silence the engine's
     *   `#pragma import_defines` line exists to prevent.
     *
     * @param description The program's text as a value (the entry only NAMES it, see `ProgramEntry`).
     * @param variant     The defines the text is compiled under.
     * @param why         Receives the first failure's reason.
     * @return The entry, or null when the program could not be compiled.
     */
    [[nodiscard]] ProgramEntry* ensureProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description, const ProgramVariant& variant, vn::String& why)
    {
        const ProgramKey key{ description->ref(), variant.bits() };
        const auto       found = programs.find(key);
        if (found != programs.end()) {
            // THE KEY IS THE IDENTITY (`C8`): a row found under this ref is THIS text's row, whatever address the value
            // that built it lived at - there is nothing left to compare, because a generation-checked id never names a
            // later occupant of its slot. The row's lease is re-stated for the live value, so the frame-end sweep does
            // not end a row this frame just used when the host re-described one identity (a revision set back).
            found->second.source = description;
            return found->second.failed ? nullptr : &found->second;
        }

        ProgramEntry entry;
        entry.source = description;

        const std::vector<std::string> defines = variant.defines();
        for (const vn::graphics::ShaderStage& stage : description->stages()) {
            if (stage.type == vn::graphics::ShaderStageType::Compute) {
                // NO STAGE IS DROPPED SILENTLY: this backend stages no compute program, and an entry that quietly
                // ignored the stage would answer "compiled" for a program it cannot run - and the draw would be
                // reported later as a missing graphics stage, which is not what is wrong (review 19 Z16). One refusal,
                // with the real cause, cached like every other refusal (`failed`).
                entry.failed = true;
                why          = vn::String(u8"vk: this backend stages no compute program (the content path is graphics only)");
                break;
            }
            SpirvModule spirv;
            if (!compileStage(stage, defines, spirv, why)) {
                entry.failed = true;
                break;
            }

            VkShaderModuleCreateInfo info{};
            info.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            info.codeSize = spirv.words.size() * sizeof(std::uint32_t);
            info.pCode    = spirv.words.data();
            VkShaderModule module = VK_NULL_HANDLE;
            if (table->vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) {
                entry.failed = true;
                why          = vn::String(u8"vk: vkCreateShaderModule refused the compiled stage");
                break;
            }
            if (stage.type == vn::graphics::ShaderStageType::Vertex) {
                entry.vertex       = module;
                entry.vertex_entry = stage.entryPoint.as_std_str();
                // WHAT THE STAGE READS, kept for the pipeline builder: a vertex input may declare fewer attributes than
                // the geometry carries, and the set that belongs in the pipeline is the one the stage declares.
                entry.vertex_locations       = std::move(spirv.input_locations);
                entry.vertex_locations_known = spirv.input_locations_known;
            }
            else {
                entry.fragment       = module;
                entry.fragment_entry = stage.entryPoint.as_std_str();
            }
        }

        if (entry.vertex_entry.empty()) {
            entry.vertex_entry = "main";
        }
        if (entry.fragment_entry.empty()) {
            entry.fragment_entry = "main";
        }

        const auto inserted = programs.emplace(key, std::move(entry));
        if (inserted.first->second.failed) {
            return nullptr;
        }
        ++program_builds_;
        return &inserted.first->second;
    }

    /**
     * @brief Gets (or uploads) one geometry revision's streams, ASKING THE RESIDENCE TABLE WHO MAY BUILD IT (F4).
     *
     * @details
     * - THREE ANSWERS, THREE FILLS (see `ResidencyClaims::admit`). `Use` returns the resident entry. `Build` fills the
     *   cache's entry and keeps the claim for the frame to publish. `Copy` fills a DETACHED entry the caller's frame
     *   owns and throws away - another driver is building this key, and waiting is the one shape in which two drivers
     *   can deadlock each other (`P2`).
     * - A REPEAT CALL PAYS NOTHING when every stream is resident, and repairs the HOLES a host release left: a
     *   release drops the buffer of the streams it named while the entry - and its other streams - stay, so the
     *   next frame uploads exactly what left (`RenderDevice::releaseContent(Buffer)`).
     * - A REFUSED BUILD IS REMEMBERED: an entry that could not be uploaded answers null from then on, so a broken
     *   geometry is reported once instead of failing the same way every frame. Its claim is NOT published - `Resident`
     *   has to mean "usable" - so the key returns to `Absent` and the next frame may claim it again (it then finds the
     *   remembered refusal and answers null without uploading).
     * - THE FRAME ASKS ONCE per description: `builds` answers every later command of the same frame, so a frame with
     *   a thousand draws of one geometry costs one admission, not a thousand.
     *
     * @param description The geometry's shape as a value (the entry only NAMES it: see `GeometryEntry`).
     * @param builds      This frame's admissions (see `FrameBuilds`).
     * @param why         Receives the first failure's reason.
     * @return The entry this frame names (the cache's, or this frame's temporary copy), or null when a stream could not
     *         be uploaded.
     */
    [[nodiscard]] GeometryEntry* ensureGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description, FrameBuilds& builds, vn::String& why)
    {
        // ONE IDENTITY FOR THE WHOLE CALL (`ref()`): the frame's memo, the residence table and this cache's table are
        // asked the same key, so no two of them can disagree about which value is being resolved (`G1`).
        const vn::graphics::ContentRef ref = description->ref();
        if (GeometryEntry* const known = builds.entryOf(ref)) {
            return known;
        }

        ResidencyClaims::Decision decision = residence.admit(ref, builds.session());
        if (decision.kind == ResidencyClaims::Decision::Kind::Use) {
            const auto found = geometries.find(ref);
            if (found != geometries.end() && !found->second->failed) {
                // THE KEY IS THE IDENTITY (`C8`), so a hit needs no identity comparison: the row found under this ref is
                // this value's row, whatever address the value that built it lived at. The lease is re-stated for the
                // live value, so the frame-end sweep does not end a row this frame just used when a host re-described
                // one identity (a revision set back).
                found->second->source = description;
                // A RESIDENT ENTRY IS DRAWN AS IT STANDS, unless it is not this description's row: a binding that
                // stopped naming the upload of the bytes it reads (a byte edit, an announced release, a segment that
                // filled), or a SHAPE the row was not built for. One comparison per binding, nothing allocated, so a
                // steady frame pays nothing here (see `bindingsCurrent`).
                if (!bindingsCurrent(*found->second, description) && republish(found->second, description, why) == nullptr) {
                    return nullptr;
                }
                builds.noteUsed(ref, *found->second);
                builds.borrow(found->second);
                return found->second.get();
            }
            // THE TABLE AND THE TABLES DISAGREE: a key the table called usable that this cache does not hold cannot be
            // used, and refusing the draw would charge the host for a bookkeeping slip. The cache is the truth, so
            // the key is forgotten and asked again - one turn, which answers Build and builds it.
            (void)residence.forget(ref);
            return ensureGeometry(description, builds, why);
        }

        if (decision.kind == ResidencyClaims::Decision::Kind::Build) {
            const auto found = geometries.find(ref);
            if (found != geometries.end() && found->second->failed) {
                // THE REFUSAL WAS REPORTED WHEN IT HAPPENED: the claim is left to `decision`, whose destructor returns
                // the key to Absent, so the answer is "broken" without pretending the key is resident.
                return nullptr;
            }
            // THE ENTRY IS A SHARED OBJECT FROM THE MOMENT IT IS PUBLISHABLE (see borrow): a frame that resolves it
            // keeps it alive while a host may already be releasing it.
            std::shared_ptr<GeometryEntry>& slot =
                found != geometries.end() ? found->second
                                          : geometries.emplace(ref, std::make_shared<GeometryEntry>(shapedFor(description))).first->second;
            // THE FILL IS THE CLAIM'S. A failure here leaves `decision` owning the ticket, so the key returns to
            // Absent at once - the next frame may try again instead of finding it Uploading forever (`P1`, `R4`).
            if (republish(slot, description, why) == nullptr) {
                return nullptr;
            }
            builds.noteUsed(ref, *slot);
            builds.borrow(slot);
            builds.noteClaim(std::move(decision.claim));
            return slot.get();
        }

        // COPY: another driver is building this key, so this frame gets its own bindings and keeps none of them (see
        // the class note and `FrameBuilds`). The copy is NOT inserted into the tables: a second entry under one key
        // would be a second thing every later frame could find. ITS UPLOADS ARE THE TABLE'S, though (see `ensureStream`),
        // so a copy that fills a missing upload hands every later reader the same bytes.
        GeometryEntry copy = shapedFor(description);
        if (!fillStreams(copy, description, why)) {
            return failGeometry(copy);
        }
        return builds.noteCopy(ref, std::move(copy));
    }

    /**
     * @brief Whether @p entry answers for @p description as it stands: false means the row must be re-resolved.
     *
     * @details
     * - ONE QUESTION, ASKED OF THE KEY: every binding must name the upload of the bytes the description reads now -
     *   `(source, revision)`, the identity of one uploaded copy (`StreamKey`). A byte edit, an announced release (the
     *   binding was left a hole) and a hole whose buffer has moved on are all "not current", and nothing else is.
     * - IT DOES NOT COMPARE THE DECLARATION OR THE SHAPE, on purpose. A ref names ONE value: a host that reports an old
     *   revision again (`Geometry::setRevision`, the hazard the SDK warns about and cannot detect) describes that
     *   identity with another value, and every table in this backend then answers with the row the ref first named.
     *   Comparing the declaration here was tried and rejected (`vk-backend.md` 2.5, `D16`): it cannot cover the VALUE
     *   half (a program's text and a buffer's contents are compared nowhere), so it would answer one contract two ways,
     *   at one live read per binding per frame. The obligation is the SDK's to make impossible, not a table's to guess.
     * - THE BOUNDS ARE THE ONE THING IT CHECKS ITSELF: a description with more channel slots than the row holds cannot
     *   be indexed by it, so the answer is "resolve", never an out-of-range read.
     *
     * @param entry       The candidate entry.
     * @param description The shape the frame names.
     * @return true when every binding names the bytes this description reads right now.
     */
    static bool bindingsCurrent(const GeometryEntry& entry, const vn::sptr<const vn::graphics::GeometryDescription>& description) noexcept
    {
        std::size_t slot = 0;
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            if (slot >= entry.streams.size()) {
                return false; // this description cannot be indexed by the row (see the note)
            }
            const ChannelBinding& binding = entry.streams[slot++];
            if (binding.upload == nullptr || binding.upload->key() != streamKeyOf(channel.channel.values.get())) {
                return false;
            }
        }
        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        if (slot != entry.streams.size() || primitives.size() != entry.indices.size()) {
            return false; // the same bounds, counted on the other side
        }
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            const IndexBinding&                   binding = entry.indices[index];
            if (slice.empty()) {
                if (binding.upload != nullptr) {
                    return false; // the primitive stopped naming indices: its binding is a hole now
                }
                continue;
            }
            if (binding.upload == nullptr || binding.upload->key() != streamKeyOf(slice.values.get())) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Re-resolves @p slot for @p description by PUBLISHING a replacement (see `GeometryEntry`).
     *
     * @details
     * - THE REPLACEMENT IS SHAPED FROM THE DESCRIPTION, never copied from the row it replaces (`G1`): the row's shape
     *   is the description's, and inheriting the old one is exactly what `bindingsCurrent` said is not current. It also
     *   re-states the lease for the LIVE value, so the frame-end sweep does not end a row this frame just used because
     *   the value that first built it ended.
     * - THE OLD ENTRY IS NOT MUTATED, IT IS DROPPED. A frame of another driver records from the entry it resolved at
     *   its head (`FrameBuilds::borrow`), so replacing a binding in place would take away the share that keeps an
     *   upload alive under a command buffer that already names it. Publishing a new object leaves the old one - and
     *   every share it holds - to exactly the frames that borrowed it.
     * - NOTHING IS PARKED HERE, because a geometry entry owns no Vulkan object (see `withdrawGeometry`).
     *
     * @param slot        The table's share of the entry (replaced).
     * @param description The geometry's shape.
     * @param why         Receives the first failure's reason.
     * @return The entry this frame may use, or null when a stream could not be resolved (the slot is then a shaped,
     *         failed entry so the refusal is remembered rather than paid again).
     */
    GeometryEntry* republish(std::shared_ptr<GeometryEntry>& slot, const vn::sptr<const vn::graphics::GeometryDescription>& description, vn::String& why)
    {
        auto replacement = std::make_shared<GeometryEntry>(shapedFor(description));
        if (!fillStreams(*replacement, description, why)) {
            return failGeometry(slot, description);
        }
        slot = std::move(replacement);
        return slot.get();
    }


    /**
     * @brief Builds one entry's SLOT SHAPE: a stream per non-empty channel (binding order) and a slot per primitive.
     *
     * @param description The geometry's shape.
     * @return The entry with every stream still missing (a null buffer) and its source leased.
     */
    static GeometryEntry shapedFor(const vn::sptr<const vn::graphics::GeometryDescription>& description)
    {
        GeometryEntry fresh;
        fresh.source = description;
        // One slot per NON-EMPTY channel, in channel order: that is the vertex-input binding order the pipeline
        // states, so a hole and its binding stay aligned.
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (!channel.channel.empty()) {
                fresh.streams.emplace_back();
            }
        }
        fresh.indices.resize(description->primitives().size());
        return fresh;
    }

    /**
     * @brief Resolves every binding of @p entry against the cache's uploads, building the ones whose bytes are absent.
     *
     * @details
     * - WHAT IS UPLOADED IS THE WHOLE BUFFER, once per `(source, revision)` (see `ensureStream`): two channels that slice
     *   one arena, and two geometries that read one buffer, share the copy. The SLICE is the reader's, so it lives on the
     *   binding (`ChannelBinding::offset`, `IndexBinding::first_index`).
     * - ONE OBSERVATION OF EACH SLICE: the length and the first element are read from the buffer the writer announced
     *   (`BufferSlice::resolvedLength`), never re-read after the copy - which is what keeps a concurrent append from
     *   moving the count between the read and the upload (`G10`).
     * - A CHANNEL WITH NO SCALARS IS A HOLE, not a failure: the segment covers nothing yet and a later revision fills it.
     *   A binding whose bytes CANNOT be uploaded is a failure, and `failGeometry` settles it.
     * - THE DRAW COUNT IS THE SMALLEST BINDING'S: a vertex index in range for one attribute and out of range for another
     *   is undefined behaviour, so the count names what every channel really holds.
     * - THE ENTRY IS ALREADY SHAPED FOR THIS DESCRIPTION, and that is a PRECONDITION, not something this function
     *   repairs: it fills slot N from channel N, so a row shaped for another shape is a caller's bug (`G4`). Every
     *   caller builds the row with `shapedFor` first - one shape source, and no second place that could disagree.
     *
     * @param entry       The entry to fill (its slot shape must already match @p description: see `shapedFor`).
     * @param description The geometry's shape.
     * @param why         Receives the first failure's reason.
     * @return true when every named binding is resolved.
     */
    [[nodiscard]] bool fillStreams(GeometryEntry& entry, const vn::sptr<const vn::graphics::GeometryDescription>& description, vn::String& why)
    {
        std::size_t   slot     = 0;
        std::uint32_t smallest = std::numeric_limits<std::uint32_t>::max();
        for (const vn::graphics::GeometryChannel& channel : description->channels()) {
            if (channel.channel.empty()) {
                continue; // an empty channel has no slot (see shapedFor) and feeds nothing
            }
            ChannelBinding&                       binding = entry.streams[slot++];
            const vn::graphics::AttributeChannel& source  = channel.channel;
            if (vertexFormatOf(source.components) == VK_FORMAT_UNDEFINED) {
                why = vn::String(u8"vk: an attribute channel states a component count Vulkan has no format for");
                return false;
            }
            const std::size_t length  = source.values != nullptr ? source.values->size() : 0U;
            const std::size_t scalars = vn::BufferSlice<float>::resolvedLength(length, source.offset, source.scalarCount);
            if (scalars == 0U) {
                binding = ChannelBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = ensureStream(source.values);
            if (upload == nullptr) {
                why = vn::String(u8"vk: a vertex channel's buffer could not be uploaded");
                return false;
            }
            binding = ChannelBinding{
                .upload       = upload,
                .offset       = static_cast<std::uint64_t>(std::min(source.offset, length)) * sizeof(float),
                .vertex_count = static_cast<std::uint32_t>(std::min<std::size_t>(scalars / source.components, std::numeric_limits<std::uint32_t>::max())),
            };
            smallest = std::min(smallest, binding.vertex_count);
        }
        entry.vertex_count = smallest == std::numeric_limits<std::uint32_t>::max() ? 0U : smallest;

        const std::span<const vn::graphics::Primitive> primitives = description->primitives();
        for (std::size_t index = 0; index < primitives.size(); ++index) {
            IndexBinding&                         binding = entry.indices[index];
            const vn::BufferSlice<std::uint32_t>& slice   = primitives[index].indices;
            if (slice.empty()) {
                binding = IndexBinding{}; // a hole: the segment covers nothing yet
                continue;
            }
            const std::shared_ptr<const StreamEntry> upload = ensureStream(slice.values);
            if (upload == nullptr) {
                why = vn::String(u8"vk: an index stream could not be uploaded");
                return false;
            }
            binding = IndexBinding{
                .upload      = upload,
                .first_index = static_cast<std::uint32_t>(std::min<std::size_t>(slice.begin(), std::numeric_limits<std::uint32_t>::max())),
                .count       = static_cast<std::uint32_t>(std::min<std::size_t>(slice.size(), std::numeric_limits<std::uint32_t>::max())),
            };
        }
        return true;
    }

    /**
     * @brief Marks one geometry entry refused: the cache keeps a broken SHAPED entry, so the refusal is not paid again.
     *
     * @details
     * - THE ENTRY IS REPLACED, NOT MUTATED. `bindingsCurrent` is false for a failed entry (every binding is a hole), so
     *   a replacement is what makes the next frame stop re-resolving it; and a frame that borrowed the old entry keeps
     *   exactly what it resolved (see `GeometryEntry`).
     * - NO OBJECT IS RELEASED HERE: the uploads the entry named are the stream table's, and they stay resident - a
     *   build that failed on ONE channel must not throw away the bytes another geometry is already drawing with.
     * - THE REASON STAYS THE CALLER'S, which is why it is not a parameter (`G4` / `G11`): a by-value copy would be
     *   MOVED OUT of the caller and never read, so the refusal would reach the host with an empty sentence - the exact
     *   silence a diagnostic exists to break.
     *
     * @param slot        The table's slot (replaced by a shaped, failed entry).
     * @param description The geometry's shape (what the replacement is shaped for).
     * @return Always null, so a caller can write `return failGeometry(...)` with its `why` still populated.
     */
    GeometryEntry* failGeometry(std::shared_ptr<GeometryEntry>& slot, const vn::sptr<const vn::graphics::GeometryDescription>& description)
    {
        auto broken    = std::make_shared<GeometryEntry>(shapedFor(description));
        broken->failed = true;
        slot           = std::move(broken);
        return nullptr;
    }

    /**
     * @brief Marks one frame-owned COPY refused (it is destroyed with the frame, so nothing else has to be told).
     *
     * @details
     * - The reason stays the caller's, for the same reason the entry overload states.
     *
     * @param entry The copy that could not be completed.
     * @return Always null, so a caller can write `return failGeometry(...)` with its `why` still populated.
     */
    GeometryEntry* failGeometry(GeometryEntry& entry)
    {
        entry.failed = true;
        return nullptr;
    }

    /**
     * @brief Gets (or builds) one graphics pipeline from a fully stated key and its shader/vertex-input data.
     *
     * @details
     * - THE PIPELINE IS BUILT FOR DYNAMIC RENDERING: `renderPass` is `VK_NULL_HANDLE` and `VkPipelineRenderingCreateInfo`
     *   states the attachment formats instead. Those formats are the key's COMPATIBILITY - the same value every target
     *   of that shape states - so the count, the colour formats and the depth/stencil format cannot disagree with the
     *   set a pass will actually attach (a render pass handle could only say "a set like mine").
     * - BOTH STAGES MUST HAVE A MODULE, and that is answered here (see the guard below): this is the only place a module
     *   reaches `vkCreateGraphicsPipelines`, so the requirement is stated once for every path instead of by each caller.
     *
     * @param key               The cache key (the portable identity plus the state this device bakes).
     * @param vertex            The compiled vertex module.
     * @param vertex_entry      The vertex stage's entry point.
     * @param fragment          The compiled fragment module.
     * @param fragment_entry    The fragment stage's entry point.
     * @param bindings          The vertex input bindings (empty for the full-screen triangle).
     * @param attributes        The vertex input attributes (empty for the full-screen triangle).
     * @param layout            The pipeline layout the program's descriptor sets agree with.
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives WHICH failure it was (see PipelineFailure); written on every failure.
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> buildPipeline(ContentPipelineKey                                    key,
                                                                VkShaderModule                                        vertex,
                                                                const std::string&                                    vertex_entry,
                                                                VkShaderModule                                        fragment,
                                                                const std::string&                                    fragment_entry,
                                                                const std::vector<VkVertexInputBindingDescription>&   bindings,
                                                                const std::vector<VkVertexInputAttributeDescription>& attributes,
                                                                VkPipelineLayout                                      layout,
                                                                vn::String&                                           why,
                                                                PipelineFailure&                                      failure)
    {
        // A GRAPHICS PIPELINE STATES BOTH STAGES, AND BOTH MUST HAVE A MODULE: Vulkan requires a vertex stage always and
        // a fragment stage unless rasterisation is discarded (this backend never discards it), and handing
        // VK_NULL_HANDLE to vkCreateGraphicsPipelines is an invalid-handle call, not a refusal. The SDK's verbs allow a
        // program with any stage list (`clearStages`, a fragment-only file), so the requirement is asked HERE - the one
        // place that states modules to the driver - instead of by each caller: it used to be two guards in two ensure
        // functions, with two sentences, and neither named the stage that was absent (review 19 Z16).
        if (vertex == VK_NULL_HANDLE || fragment == VK_NULL_HANDLE) {
            failure = PipelineFailure::StageMissing;
            why     = vertex == VK_NULL_HANDLE ? vn::String(u8"vk: the program declares no vertex stage, so there is no graphics pipeline to state")
                                               : vn::String(u8"vk: the program declares no fragment stage, so there is no graphics pipeline to state");
            return nullptr;
        }

        const auto found = pipelines.find(key);
        if (found != pipelines.end()) {
            return found->second;
        }

        std::vector<VkVertexInputBindingDescription>   input_bindings = bindings;
        std::vector<VkVertexInputAttributeDescription> input_attributes = attributes;

        // WHAT THE PIPELINE STATES. The resolved state selects the pipeline variant; values that are DYNAMIC state
        // (viewport, scissor, line width, depth-bias values) are set per draw and never recompile anything.
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName  = vertex_entry.c_str();
        stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName  = fragment_entry.c_str();

        VkPipelineVertexInputStateCreateInfo vertex_input{};
        vertex_input.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertex_input.vertexBindingDescriptionCount   = static_cast<std::uint32_t>(input_bindings.size());
        vertex_input.pVertexBindingDescriptions      = input_bindings.empty() ? nullptr : input_bindings.data();
        vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(input_attributes.size());
        vertex_input.pVertexAttributeDescriptions    = input_attributes.empty() ? nullptr : input_attributes.data();

        VkPipelineInputAssemblyStateCreateInfo assembly{};
        assembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = StateMapping::topology(key.identity.topology);

        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1U;
        viewport.scissorCount  = 1U;

        // EVERY RASTER ITEM IS DYNAMIC (see the dynamic list below): the static fields carry a valid neutral value the
        // driver ignores. `depthBiasEnable` stays TRUE so `vkCmdSetDepthBias` is legal without re-enabling it per draw.
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode             = VK_POLYGON_MODE_FILL;
        raster.cullMode                = VK_CULL_MODE_NONE;
        raster.frontFace               = StateMapping::kFrontFace;
        raster.depthBiasEnable         = VK_TRUE;
        raster.depthBiasConstantFactor = 0.0F;
        raster.depthBiasSlopeFactor    = 0.0F;
        raster.lineWidth               = 1.0F;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        // THE SAMPLE COUNT COMES FROM THE TARGET'S SHAPE, not from this file: a pipeline's rasterisation sample count
        // must equal the subpass' colour attachment count, and `compatibility` is the shape half of the key - so the
        // same value the rendering instance states reaches the pipeline. The key compares it, which is why a
        // single-sample and a multisampled target never share one compiled pipeline.
        multisample.rasterizationSamples = StateMapping::sampleCount(key.identity.compatibility.samples);

        // The depth items are dynamic too (see the dynamic list): the static state is neutral and ignored.
        VkPipelineDepthStencilStateCreateInfo depth{};
        depth.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depth.depthTestEnable  = VK_FALSE;
        depth.depthWriteEnable = VK_FALSE;
        depth.depthCompareOp   = VK_COMPARE_OP_ALWAYS;

        // THE ATTACHMENT COUNT IS THE COMPATIBILITY'S (see the note above): it is the blend state's array length (one
        // entry per attachment the pass declares) AND the rendering info's colour count, because a dynamic-rendering
        // pipeline is only valid for the set its format list describes. Blend enable and the factors remain DYNAMIC, so
        // every entry carries the same neutral value and the recorder issues the per-attachment commands.
        const std::vector<vn::graphics::DeviceFormat>& color_formats = key.identity.compatibility.device_color_formats;
        std::vector<VkPipelineColorBlendAttachmentState> blend_attachments(color_formats.size());
        for (VkPipelineColorBlendAttachmentState& attachment : blend_attachments) {
            attachment.blendEnable         = VK_FALSE;
            attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            attachment.colorBlendOp        = VK_BLEND_OP_ADD;
            attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            attachment.alphaBlendOp        = VK_BLEND_OP_ADD;
            attachment.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        }

        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = static_cast<std::uint32_t>(blend_attachments.size());
        // A DEPTH-ONLY PASS has no attachment to blend into; the array is no more valid than an empty one (the fragment's
        // writes are discarded, which is what a shadow pass states by writing no colour).
        blend.pAttachments    = blend_attachments.empty() ? nullptr : blend_attachments.data();

        // THE TWELVE DYNAMIC ITEMS, and the reason the key has no state: the four the recorder has always set
        // (viewport, scissor, line width, depth bias) plus cull, the front face and the depth items (all CORE in Vulkan
        // 1.3) plus polygon mode and blend enable/equation (`VK_EXT_extended_dynamic_state3`, the one extension this
        // floor requires). FRONT FACE IS HERE BECAUSE A DRAW'S PLACEMENT CAN MIRROR IT (DrawItem::reversesWinding): one
        // dynamic item serves every handedness, where a pipeline key would double the cache for one bit.
        const VkDynamicState             dynamic_states[12]{ VK_DYNAMIC_STATE_VIEWPORT,
                                                             VK_DYNAMIC_STATE_SCISSOR,
                                                             VK_DYNAMIC_STATE_LINE_WIDTH,
                                                             VK_DYNAMIC_STATE_DEPTH_BIAS,
                                                             VK_DYNAMIC_STATE_CULL_MODE,
                                                             VK_DYNAMIC_STATE_FRONT_FACE,
                                                             VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
                                                             VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                                                             VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
                                                             VK_DYNAMIC_STATE_POLYGON_MODE_EXT,
                                                             VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT,
                                                             VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT };
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 12U;
        dynamic.pDynamicStates    = dynamic_states;

        VkGraphicsPipelineCreateInfo info{};
        info.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.stageCount          = 2U;
        info.pStages             = stages;
        info.pVertexInputState   = &vertex_input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState      = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState   = &multisample;
        info.pDepthStencilState  = &depth;
        info.pColorBlendState    = &blend;
        info.pDynamicState       = &dynamic;
        info.layout              = layout;
        // DYNAMIC RENDERING: no render pass to be compatible with, and the attachment formats say what the pipeline was
        // built for (see the method note). `viewMask` stays 0 - no multiview.
        std::vector<VkFormat> color_attachment_formats;
        color_attachment_formats.reserve(color_formats.size());
        for (const vn::graphics::DeviceFormat& format : color_formats) {
            color_attachment_formats.push_back(static_cast<VkFormat>(format.code));
        }
        const VkFormat depth_format = static_cast<VkFormat>(key.identity.compatibility.device_depth_format.code);
        VkPipelineRenderingCreateInfo rendering{};
        rendering.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering.colorAttachmentCount    = static_cast<std::uint32_t>(color_attachment_formats.size());
        rendering.pColorAttachmentFormats = color_attachment_formats.empty() ? nullptr : color_attachment_formats.data();
        rendering.depthAttachmentFormat   = depth_format;
        // A COMBINED DEPTH/STENCIL FORMAT STATES BOTH: the pipeline's stencil format is the same handle, which is what a
        // rendering instance attaching that image uses for its depth AND stencil aspect.
        rendering.stencilAttachmentFormat = depth_format != VK_FORMAT_UNDEFINED &&
                                                    (depthAspectMask(depth_format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0U
                                                ? depth_format
                                                : VK_FORMAT_UNDEFINED;
        info.renderPass          = VK_NULL_HANDLE;
        info.pNext               = &rendering;

        // THE CACHE'S ONLY WITNESS (see setCreationFeedback): with feedback enabled the driver answers, per creation,
        // whether it served this pipeline out of the cache. The structure is chained when the device offers it; a
        // device without it builds exactly the same pipelines and reports no hit at all.
        VkPipelineCreationFeedback         overall_feedback{};
        VkPipelineCreationFeedbackCreateInfo feedback_info{};
        if (creation_feedback) {
            feedback_info.sType                            = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
            feedback_info.pPipelineCreationFeedback        = &overall_feedback;
            feedback_info.pipelineStageCreationFeedbackCount = 0U;
            // THE RENDERING INFO IS THE TAIL OF THE CHAIN either way: feedback first, then the attachment formats.
            feedback_info.pNext                            = &rendering;
            info.pNext                                     = &feedback_info;
        }

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (table->vkCreateGraphicsPipelines(device, pipeline_cache, 1U, &info, nullptr, &pipeline) != VK_SUCCESS) {
            // THE SENTENCE IS THE PIPELINE'S, not the content path's: the full-screen path comes through here too, and it
            // used to forward "the content pipeline could not be built" for a screen pipeline.
            failure = PipelineFailure::DriverRefused;
            why     = vn::String(u8"vk: the graphics pipeline could not be built (see the loader's report)");
            return nullptr;
        }
        ++created_;
        if ((overall_feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) != 0U) {
            ++cache_hits_;
        }
        auto handle      = std::make_shared<PipelineHandle>();
        handle->pipeline = pipeline;
        pipelines.emplace(std::move(key), handle);
        return handle;
    }

    /**
     * @brief Gets (or builds) the pipeline of a CONTENT draw.
     *
     * @details
     * - The vertex layout is the geometry's channel list: one binding per channel, at the channel's location and with
     *   its component count - the same arrangement `ensureGeometry` uploaded.
     *
     * @param program           The compiled program (both stages required).
     * @param identity          The program's identity (see `ProgramKey`; the pipeline key's program half).
     * @param geometry          The geometry whose channels state the vertex layout.
     * @param variant           The variant the program was compiled under (see ProgramVariant).
     * @param instanced         Whether the command reads an instance stream (one more binding at 12-15).
     * @param compatibility     The target's pipeline compatibility (the key's shape half).
     * @param topology          The draw's effective topology (the SDK enum: the key carries it, the create-info maps it).
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives which failure it was (see PipelineFailure).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureContentPipeline(const ProgramEntry&                          program,
                                                                        const vn::graphics::ContentRef&              identity,
                                                                        const vn::sptr<const vn::graphics::GeometryDescription>& geometry,
                                                                        const ProgramVariant&                        variant,
                                                                        bool                                         instanced,
                                                                        const vn::graphics::RenderPassCompatibility& compatibility,
                                                                        vn::graphics::Topology                       topology,
                                                                        vn::String&                                  why,
                                                                        PipelineFailure&                             failure)
    {
        ContentPipelineKey key;
        key.identity.kind          = vn::graphics::DrawKind::Scene;
        key.identity.program       = identity;
        key.identity.variant       = variant.bits();
        key.identity.compatibility = compatibility;
        key.identity.topology      = topology;
        for (const vn::graphics::GeometryChannel& channel : geometry->channels()) {
            if (channel.channel.empty()) {
                continue;
            }
            key.identity.vertex_layout.attributes.push_back(vn::graphics::VertexLayoutSlot{ channel.location, channel.channel.components });
        }
        const std::size_t geometry_channels = key.identity.vertex_layout.attributes.size();
        if (instanced) {
            // THE INSTANCE MATRIX IS FOUR vec4 COLUMNS at locations 12-15 (see ShaderAbi's InstanceModel), supplied by
            // ONE binding whose stride is the matrix - the same shape the engine's vertex stage declares under
            // `VN_INSTANCED`. Putting the entries in the key's slot list is what makes two layouts different keys.
            const std::uint32_t first = vn::graphics::attributeLocation(vn::graphics::VertexAttribute::InstanceModel);
            for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
                key.identity.vertex_layout.attributes.push_back(vn::graphics::VertexLayoutSlot{ first + column, 4U });
            }
        }

        std::vector<VkVertexInputBindingDescription>   bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        bindings.reserve(geometry_channels + 1U);
        attributes.reserve(key.identity.vertex_layout.attributes.size());
        for (std::size_t index = 0; index < geometry_channels; ++index) {
            // ONLY WHAT THE VERTEX STAGE READS. A geometry carries the channels its data has; a program reads the ones
            // it declares, and a pipeline that names the rest describes a vertex input nobody wrote (validation says
            // so: "attribute at location N not consumed by vertex shader") and makes a draw fetch what it never uses.
            // The binding NUMBER stays the geometry channel's index - that is the slot the draw binds the stream to -
            // so narrowing leaves the binding side alone (see ContentDraw's vkCmdBindVertexBuffers).
            const vn::graphics::VertexLayoutSlot& slot = key.identity.vertex_layout.attributes[index];
            if (!program.vertexStageReads(slot.location)) {
                continue;
            }
            const std::uint32_t binding    = static_cast<std::uint32_t>(index);
            const std::uint32_t components = slot.components;
            VkVertexInputBindingDescription binding_description{};
            binding_description.binding   = binding;
            binding_description.stride    = components * static_cast<std::uint32_t>(sizeof(float));
            binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
            bindings.push_back(binding_description);

            VkVertexInputAttributeDescription attribute{};
            attribute.location = slot.location;
            attribute.binding  = binding;
            attribute.format   = vertexFormatOf(components);
            attribute.offset   = 0U;
            attributes.push_back(attribute);
        }
        // The instance stream is declared only when the stage reads it (a depth-only or unlit program may not); its
        // binding keeps the LAST slot because that is where the draw binds the matrix (see ContentDraw). Asking about
        // the FIRST column is enough: the four are one matrix input, so they are either all declared or none is.
        if (instanced && program.vertexStageReads(key.identity.vertex_layout.attributes[geometry_channels].location)) {
            VkVertexInputBindingDescription binding_description{};
            binding_description.binding   = static_cast<std::uint32_t>(geometry_channels);
            binding_description.stride    = vn::graphics::kInstanceMatrixColumns * 4U * static_cast<std::uint32_t>(sizeof(float));
            binding_description.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
            bindings.push_back(binding_description);
            for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
                VkVertexInputAttributeDescription attribute{};
                attribute.location = key.identity.vertex_layout.attributes[geometry_channels + column].location;
                attribute.binding  = binding_description.binding;
                attribute.format   = vertexFormatOf(4U);
                attribute.offset   = column * 4U * static_cast<std::uint32_t>(sizeof(float));
                attributes.push_back(attribute);
            }
        }

        return buildPipeline(std::move(key),
                             program.vertex,
                             program.vertex_entry,
                             program.fragment,
                             program.fragment_entry,
                             bindings,
                             attributes,
                             content_pipeline_layout,
                             why,
                             failure);
    }

    /**
     * @brief Gets (or builds) the pipeline of a FULL-SCREEN draw: the engine's full-screen vertex stage + the draw's
     *        fragment stage, with no vertex input.
     *
     * @param fragment          The compiled FRAGMENT program (its description is the key's program half).
     * @param identity          The fragment program's identity (see `ProgramKey`).
     * @param vertex            The compiled full-screen vertex stage (see `fullscreen_vertex`).
     * @param compatibility     The destination's pipeline compatibility.
     * @param why               Receives the reason when the pipeline could not be built.
     * @param failure           Receives which failure it was (see PipelineFailure).
     * @return The pipeline's share, or empty.
     */
    [[nodiscard]] std::shared_ptr<PipelineHandle> ensureFullscreenPipeline(const ProgramEntry&                          fragment,
                                                                           const vn::graphics::ContentRef&              identity,
                                                                           const ProgramEntry&                          vertex,
                                                                           const vn::graphics::RenderPassCompatibility& compatibility,
                                                                           vn::String&                                  why,
                                                                           PipelineFailure&                             failure)
    {
        ContentPipelineKey key;
        key.identity.kind          = vn::graphics::DrawKind::Fullscreen;
        key.identity.program       = identity;
        key.identity.compatibility = compatibility;
        key.identity.topology      = vn::graphics::Topology::Triangles; // the canonical full-screen triangle

        return buildPipeline(std::move(key),
                             vertex.vertex,
                             vertex.vertex_entry,
                             fragment.fragment,
                             fragment.fragment_entry,
                             {},
                             {},
                             fullscreen_pipeline_layout,
                             why,
                             failure);
    }

    /**
     * @brief Resolves one scene command's program, streams and pipeline (building each on a miss).
     *
     * @param command           The command to resolve.
     * @param pass              The pass drawing it (its program override and state are read).
     * @param default_program   The program content without one of its own is drawn with, or null.
     * @param compatibility     The target's pipeline compatibility (the attachment formats AND colour count).
     * @param plan              Receives what was resolved (untouched when this answers false).
     * @param refusal           Receives the reason a command could not be resolved, with its code and category.
     * @param builds            This frame's admissions (see FrameBuilds).
     * @return true when the command can be recorded.
     *
     * @note A command the pass' SELECTION excludes (see PassSelection) answers false with @p refusal untouched: the
     *       pass asked for the content's opaque set, so nothing failed - the empty plan is how the recorder skips it.
     */
    [[nodiscard]] bool planCommand(const vn::graphics::DrawItem&                  command,
                                   const vn::graphics::PassDraw&                       pass,
                                   const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                   const vn::graphics::RenderPassCompatibility& compatibility,
                                   FrameHead::DrawPlan&                                plan,
                                   ContentRefusal&                                     refusal,
                                   FrameBuilds&                                        builds)
    {
        // A FAILURE LEAVES AN EMPTY PLAN (`pipeline == VK_NULL_HANDLE` is what the recorder skips) - via `clear()`, NOT
        // a fresh DrawPlan: the plan's stream vector lives in the frame head's reused storage, and assigning over it
        // freed and reallocated that storage on every command of every frame (the exact defect the head's file note
        // promises cannot happen).
        plan.clear();
        // THE PASS' SELECTION, BEFORE ANYTHING IS RESOLVED (see PassSelection): a pass that records only occluders - a
        // depth map somebody samples - has nothing to draw for a command the sort calls transparent, and that is not a
        // refusal: the pass asked for the content's opaque set and this command is not in it. So the plan stays empty
        // (the recorder skips exactly this command) while the pass' other commands keep theirs.
        if (pass.selection == vn::graphics::PassSelection::Opaque && command.isTransparent()) {
            return false;
        }
        const vn::sptr<const vn::graphics::ShaderProgramDescription> stated_program =
            pass.program_override_description != nullptr ? pass.program_override_description : command.programDescription();
        const vn::sptr<const vn::graphics::ShaderProgramDescription> program_description =
            stated_program != nullptr ? stated_program : default_program;
        if (program_description == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::NoProgram),
                           vn::String(u8"vk: a content draw named no program and the device has no default content program"));
            return false;
        }

        const vn::sptr<const vn::graphics::GeometryDescription> geometry = command.geometryDescription();
        if (geometry == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::NoGeometry),
                           vn::String(u8"vk: a content draw carried no geometry description"));
            return false;
        }
        const std::span<const vn::graphics::Primitive> primitives = geometry->primitives();
        if (command.primitive_index >= primitives.size()) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::PrimitiveAbsent),
                           vn::String(u8"vk: a content draw named a primitive its geometry does not have"));
            return false;
        }

        // THE MATERIAL AND THE VARIANT, before anything is compiled: the texture slots select `VN_TEXTURED` and the
        // geometry's channels select the colour and texcoord names (see variantOf). Resolved HERE so
        // a warm-up and the frame that follows it cannot compile different programs for one drawable (G1).
        vn::sptr<const vn::graphics::MaterialDescription> material = command.material_description;
        if (material == nullptr && command.material != nullptr) {
            material = command.material->description();
        }
        const bool           instanced = command.instance_transforms.values != nullptr && command.instance_count != 0U;
        const ProgramVariant variant   = variantOf(*geometry, material.get(), instanced);

        vn::String          build_why;
        const vn::graphics::ContentRef program_identity = program_description->ref();
        ProgramEntry* const compiled                    = ensureProgram(program_description, variant, build_why);
        if (compiled == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(ContentRefusalCause::ProgramRefused),
                           build_why.empty() ? vn::String(u8"vk: the content program could not be compiled") : std::move(build_why));
            return false;
        }
        GeometryEntry* const streams = ensureGeometry(geometry, builds, build_why);
        if (streams == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::GeometryRefused),
                           build_why.empty() ? vn::String(u8"vk: the geometry's streams could not be uploaded") : std::move(build_why));
            return false;
        }
        std::shared_ptr<const StreamEntry> instances;
        if (instanced) {
            instances = resolveInstanceStream(command.instance_transforms, build_why);
            if (instances == nullptr) {
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::InstanceStreamRefused),
                               build_why.empty() ? vn::String(u8"vk: the instance stream could not be uploaded") : std::move(build_why));
                return false;
            }
        }

        // THE STATE, RESOLVED ONCE PER COMMAND (pass override > content > defaults; see StateResolution.hpp). No item
        // of it selects a pipeline any more: the recorder issues every one as a command (see ContentDraw). The
        // transparency class travels WITH the state, so the blend this resolves is the one the sort's answer implies
        // (review 17 W2: the order and the rasteriser ask one question, not two).
        plan.resolved = vn::graphics::resolveRenderState(command.authored_state,
                                                         pass.state,
                                                         primitives[command.primitive_index].topology,
                                                         command.isTransparent());
        // THE COUNT IS THE COMPATIBILITY'S (see buildPipeline): the blend commands the recorder issues and the colour
        // count the rendering instance states are the same number, because both are derived from this one value.
        plan.color_attachments = static_cast<std::uint32_t>(compatibility.device_color_formats.size());
        vn::String                            pipeline_why;
        PipelineFailure                       pipeline_failure{ PipelineFailure::DriverRefused }; // written on every failure (see buildPipeline)
        const std::shared_ptr<PipelineHandle> pipeline_handle =
            ensureContentPipeline(*compiled, program_identity, geometry, variant, instanced, compatibility, plan.resolved.topology, pipeline_why, pipeline_failure);
        if (pipeline_handle == nullptr) {
            // A PROGRAM THAT RESOLVED NO MODULE FOR A STAGE IS NOT A PIPELINE THE DRIVER REFUSED (review 19 Z16): the two
            // codes send a host to different places - the program's stage list, or the state the draw resolves to - so the
            // level that failed names itself instead of every caller reporting "pipeline".
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(pipeline_failure == PipelineFailure::StageMissing ? ContentRefusalCause::ProgramStageMissing
                                                                                                : ContentRefusalCause::PipelineRefused),
                           pipeline_why.empty() ? vn::String(u8"vk: the content pipeline could not be built") : std::move(pipeline_why));
            return false;
        }
        plan.pipeline = pipeline_handle->pipeline;
        // THE HANDLES ABOVE ARE COPIES, SO THE FRAME MUST KEEP WHAT THEY NAME (see `borrow`): a host release or a
        // revision replacement that lands while this frame records destroys nothing this plan already holds.
        builds.borrow(pipeline_handle);
        if (instances != nullptr) {
            builds.borrow(instances);
        }
        plan.material    = std::move(material);
        plan.variant     = variant;
        plan.vertex_count = streams->vertex_count;
        plan.vertex_streams.reserve(streams->streams.size());
        for (const ChannelBinding& binding : streams->streams) {
            // ONE BINDING PER CHANNEL SLOT, IN CHANNEL ORDER, because the pipeline states binding N as the N-th non-empty
            // channel (see `ensureContentPipeline`). The bytes are shared, so what distinguishes two readers of one
            // upload is the OFFSET the binding carries - a hole stays a null handle with offset 0, exactly as before.
            plan.vertex_streams.push_back(FrameHead::DrawPlan::VertexBinding{
              binding.upload != nullptr ? binding.upload->buffer : VK_NULL_HANDLE,
              static_cast<VkDeviceSize>(binding.offset),
            });
        }
        plan.instance_buffer = instances != nullptr ? instances->buffer : VK_NULL_HANDLE;
        if (command.primitive_index < streams->indices.size()) {
            const IndexBinding& index = streams->indices[command.primitive_index];
            plan.index_buffer         = index.upload != nullptr ? index.upload->buffer : VK_NULL_HANDLE;
            plan.index_count          = index.count;
            plan.first_index          = index.first_index;
        }
        return true;
    }

    /**
     * @brief Resolves one full-screen draw's fragment program and pipeline (see @ref planCommand for the shared idea).
     *
     * @param draw              The full-screen draw (its fragment program is read).
     * @param pass              The pass drawing it (state is read).
     * @param compatibility     The destination's pipeline compatibility.
     * @param plan              Receives what was resolved.
     * @param refusal           Receives the reason the draw could not be resolved, with its code and category.
     * @param builds            This frame's book: the pipeline this resolves is borrowed for the frame's life.
     * @return true when the draw can be recorded.
     */
    [[nodiscard]] bool planFullscreen(const vn::graphics::DrawPacket&              draw,
                                      const vn::graphics::PassDraw&                pass,
                                      const vn::graphics::RenderPassCompatibility& compatibility,
                                      FrameHead::DrawPlan&                         plan,
                                      ContentRefusal&                              refusal,
                                      FrameBuilds&                                 builds)
    {
        // AN EMPTY PLAN IS "THIS DRAW RECORDS NOTHING" - via clear(), not a fresh DrawPlan (see planCommand).
        plan.clear();
        // THE PROGRAM'S TEXT: the ONE value the frame carries (there is no live program field).
        vn::sptr<const vn::graphics::ShaderProgramDescription> fragment_description = draw.program_description;
        if (fragment_description == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::FullscreenNoProgram),
                           vn::String(u8"vk: a full-screen draw named no fragment program"));
            return false;
        }

        vn::String                build_why;
        ProgramEntry* const       fragment = ensureProgram(fragment_description, ProgramVariant{}, build_why);
        if (fragment == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(ContentRefusalCause::FullscreenProgramRefused),
                           build_why.empty() ? vn::String(u8"vk: the full-screen fragment program could not be compiled") : std::move(build_why));
            return false;
        }
        ProgramEntry* const vertex = ensureProgram(fullscreen_vertex, ProgramVariant{}, build_why);
        if (vertex == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(ContentRefusalCause::FullscreenProgramRefused),
                           build_why.empty() ? vn::String(u8"vk: the full-screen vertex program could not be compiled") : std::move(build_why));
            return false;
        }

        // THE STATE, resolved from the pass (a full-screen packet has no per-command state of its own) - WITH THE DEPTH
        // POLICY FORCED OFF. A full-screen packet is the canonical triangle at z = 0.0, which under this engine's
        // reverse-Z convention is the FAR plane: any depth test against what the destination carries discards every
        // fragment. The destinations that expose this are exactly the ones the reference backend's M4b rule names: a
        // window pass' depth attachment clears D24 to 0 (far), and the deferred chain's composite BORROWS the G-buffer's
        // depth. The pass' depth policy is about the CONTENT it draws into that target, not about this call.
        vn::graphics::PassRenderState fullscreen_state = pass.state;
        fullscreen_state.depth                         = vn::graphics::DepthPolicy::Disabled;
        plan.resolved          = vn::graphics::resolveRenderState(vn::graphics::RenderState{}, fullscreen_state, vn::graphics::Topology::Triangles);
        plan.color_attachments = static_cast<std::uint32_t>(compatibility.device_color_formats.size());
        vn::String                            pipeline_why;
        PipelineFailure                       pipeline_failure{ PipelineFailure::DriverRefused }; // written on every failure (see buildPipeline)
        const std::shared_ptr<PipelineHandle> pipeline_handle = ensureFullscreenPipeline(
            *fragment, fragment_description->ref(), *vertex, compatibility, pipeline_why, pipeline_failure);
        if (pipeline_handle == nullptr) {
            refusal.refuse(vn::graphics::DiagnosticCategory::CompileFailed,
                           contentRefusalCode(pipeline_failure == PipelineFailure::StageMissing ? ContentRefusalCause::ProgramStageMissing
                                                                                                : ContentRefusalCause::FullscreenPipelineRefused),
                           pipeline_why.empty() ? vn::String(u8"vk: the full-screen pipeline could not be built") : std::move(pipeline_why));
            return false;
        }
        plan.pipeline = pipeline_handle->pipeline;
        builds.borrow(pipeline_handle); // see planCommand: the handle is a copy of what the frame must keep alive
        return true;
    }

    /** @brief Destroys every compiled program (and its modules). */
    void destroyPrograms() noexcept
    {
        for (auto& [description, entry] : programs) {
            (void)description;
            if (entry.vertex != VK_NULL_HANDLE) {
                table->vkDestroyShaderModule(device, entry.vertex, nullptr);
            }
            if (entry.fragment != VK_NULL_HANDLE) {
                table->vkDestroyShaderModule(device, entry.fragment, nullptr);
            }
        }
        programs.clear();
    }

    /** @brief Forgets every geometry entry (the uploads it named are `destroyStreams`'). */
    void destroyGeometries() noexcept
    {
        geometries.clear();
    }

    /** @brief Destroys every uploaded stream buffer (a teardown is not a release: it moves no counter). */
    void destroyStreams() noexcept
    {
        for (auto& [key, entry] : streams) {
            (void)key;
            if (entry != nullptr) {
                destroyBuffer(entry->buffer, entry->memory);
            }
        }
        streams.clear();
    }

    /** @brief Destroys every pipeline. */
    void destroyPipelines() noexcept
    {
        for (auto& [key, handle] : pipelines) {
            (void)key;
            if (handle != nullptr && handle->pipeline != VK_NULL_HANDLE) {
                table->vkDestroyPipeline(device, handle->pipeline, nullptr);
                handle->pipeline = VK_NULL_HANDLE;
            }
        }
        pipelines.clear();
    }

    /**
     * @brief The content numbers, computed WITH the lock held (the caller owns it; see @c lock).
     *
     * @return The numbers (see Progress).
     */
    Progress progressLocked() const noexcept
    {
        Progress out;
        out.stream_builds     = stream_builds_;
        out.stream_bytes      = stream_bytes_;
        out.stream_releases   = stream_releases_;
        out.program_builds    = program_builds_;
        out.pipeline_builds   = created_;
        out.pipeline_releases = pipeline_releases_;
        out.pipelines_live    = static_cast<std::uint32_t>(pipelines.size());
        // LIVE, FROM THE TABLE: ONE ROW PER UPLOADED BUFFER, so two geometries (or two channels) that share an arena
        // count once - which is the number the residency question is actually about, and the number a release of one
        // `Buffer` moves.
        for (const auto& [key, entry] : streams) {
            (void)key;
            if (entry != nullptr && entry->buffer != VK_NULL_HANDLE) {
                ++out.streams_live;
                out.stream_bytes_live += entry->bytes;
            }
        }
        // The uploads are streams too: a command that read one paid for its bytes and fills a row of the same ledger
        // (see ResidencyKind::Geometry), so a host release that drops one is visible there like any other.
        return out;
    }

    /**
     * @brief Destroys every Vulkan object and blanks the books (the body of the public @c destroy, called with the lock).
     *
     * @details
     * - ONE IMPLEMENTATION, TWO CALLERS: `create` needs the same teardown at its start and on every failed step, and it
     *   already holds the lock - calling the public verb there would deadlock a non-recursive mutex (see `Lock`).
     */
    void destroyAll() noexcept
    {
        // A TEARDOWN DESTROYS, IT DOES NOT PARK: the device has idled its queue before calling this, so nothing can
        // still name what is about to go - and a park here would outlive the queue that would have run it.
        park = {};
        images.setRetirement({});
        // THE RESIDENCE TABLE GOES WITH THE ENTRIES: nothing is resident after a teardown, and a claim that outlives
        // one (a frame destroyed with the device) becomes stale rather than resurrecting what the device let go.
        residence.clear();
        if (device != VK_NULL_HANDLE && table != nullptr) {
            images.destroy();
            destroyPipelines();
            destroyPrograms();
            destroyGeometries();
            destroyStreams();
            if (pipeline_cache != VK_NULL_HANDLE) {
                table->vkDestroyPipelineCache(device, pipeline_cache, nullptr);
                pipeline_cache = VK_NULL_HANDLE;
            }
            if (content_pipeline_layout != VK_NULL_HANDLE) {
                table->vkDestroyPipelineLayout(device, content_pipeline_layout, nullptr);
                content_pipeline_layout = VK_NULL_HANDLE;
            }
            if (fullscreen_pipeline_layout != VK_NULL_HANDLE) {
                table->vkDestroyPipelineLayout(device, fullscreen_pipeline_layout, nullptr);
                fullscreen_pipeline_layout = VK_NULL_HANDLE;
            }
            for (VkDescriptorSetLayout* layout : { &content_set_layout, &draw_set_layout, &fullscreen_set_layout }) {
                if (*layout != VK_NULL_HANDLE) {
                    table->vkDestroyDescriptorSetLayout(device, *layout, nullptr);
                    *layout = VK_NULL_HANDLE;
                }
            }
        }
        table             = nullptr;
        device            = VK_NULL_HANDLE;
        allocator         = nullptr;
        fullscreen_vertex   = nullptr;
        stream_builds_      = 0;
        stream_bytes_       = 0;
        stream_releases_    = 0;
        program_builds_     = 0;
        pipeline_releases_  = 0;
        created_            = 0;
        cache_hits_         = 0;
        preload_refused_    = false;
        preload_handed_     = false;
    }

};

ContentCaches::FrameBuilds::FrameBuilds() noexcept = default;

ContentCaches::FrameBuilds::FrameBuilds(const ResidencyClaims::FrameDriverId session) noexcept
  : session_(session)
{
}

ContentCaches::FrameBuilds::~FrameBuilds()
{
    reset();
}

ContentCaches::FrameBuilds::FrameBuilds(FrameBuilds&& other) noexcept
  : session_(other.session_)
  , resolved_(std::move(other.resolved_))
  , claimed_(std::move(other.claimed_))
  , copies_(std::move(other.copies_))
  , borrowed_(std::move(other.borrowed_))
{
}

ContentCaches::FrameBuilds& ContentCaches::FrameBuilds::operator=(FrameBuilds&& other) noexcept
{
    if (this != &other) {
        reset();
        session_  = other.session_;
        resolved_ = std::move(other.resolved_);
        claimed_  = std::move(other.claimed_);
        copies_   = std::move(other.copies_);
        borrowed_ = std::move(other.borrowed_);
    }
    return *this;
}

ResidencyClaims::FrameDriverId ContentCaches::FrameBuilds::session() const noexcept
{
    return session_;
}

ContentCaches::GeometryEntry* ContentCaches::FrameBuilds::entryOf(const vn::graphics::ContentRef& ref) const noexcept
{
    const auto found = resolved_.find(ref);
    return found != resolved_.end() ? found->second : nullptr;
}

void ContentCaches::FrameBuilds::noteUsed(const vn::graphics::ContentRef& ref, GeometryEntry& entry)
{
    resolved_.emplace(ref, &entry);
}

void ContentCaches::FrameBuilds::noteClaim(ResidencyClaims::Claim claim)
{
    claimed_.push_back(std::move(claim));
}

void ContentCaches::FrameBuilds::borrow(const std::shared_ptr<const void>& entry)
{
    if (entry == nullptr) {
        return;
    }
    // DEDUPLICATED BY ADDRESS: a frame that resolves one geometry two hundred times takes ONE share (see the header),
    // and the list is short because it holds distinct entries, not draws.
    const auto known =
        std::find_if(borrowed_.begin(), borrowed_.end(), [&entry](const std::shared_ptr<const void>& held) { return held.get() == entry.get(); });
    if (known == borrowed_.end()) {
        borrowed_.push_back(entry);
    }
}

ContentCaches::GeometryEntry* ContentCaches::FrameBuilds::noteCopy(const vn::graphics::ContentRef& ref, GeometryEntry copy)
{
    // THE COPY LIVES IN THIS OBJECT, NOT IN THE CACHE (see the class note): the cache's tables are keyed by identity,
    // and a second entry under one key would be a second thing every later frame could find.
    copies_.push_back(std::make_unique<GeometryEntry>(std::move(copy)));
    GeometryEntry* const stored = copies_.back().get();
    resolved_.emplace(ref, stored);
    return stored;
}

void ContentCaches::FrameBuilds::publishAll()
{
    // EVERY CLAIM HERE NAMES A USABLE FILL: a failed build never records one (its ticket withdraws where the failure
    // happened). A claim whose key a host released in the meantime answers `stale` - counted, not an error.
    for (ResidencyClaims::Claim& claim : claimed_) {
        (void)claim.publish();
    }
}

void ContentCaches::FrameBuilds::reset() noexcept
{
    // THE CLAIMS FIRST (their destructor puts an unresolved key back to Absent - P1's prevention, not its cleanup),
    // THEN THE COPIES - which own no Vulkan object, so dropping them is all there is to do (`ensureStream` put their
    // uploads in the cache's table) - AND THE BORROWS LAST, because they are what tells the park the frame is over.
    claimed_.clear();
    copies_.clear();
    resolved_.clear();
    borrowed_.clear();
}

ContentCaches::ContentCaches()
  : impl(std::make_unique<Impl>())
{
}

ContentCaches::~ContentCaches()
{
    destroy();
}


bool ContentCaches::create(const VolkDeviceTable&     table,
                           const VkDevice             device,
                           MemoryAllocator&           allocator,
                           const std::uint32_t        uniform_alignment,
                           const std::span<const std::byte> pipeline_cache_data)
{
    const Lock held = lock();
    impl->destroyAll();
    if (device == VK_NULL_HANDLE) {
        return false;
    }

    impl->table             = &table;
    impl->device            = device;
    impl->allocator         = &allocator;
    impl->uniform_alignment = uniform_alignment != 0U ? uniform_alignment : kDefaultUniformAlignment;

    // THE CONTENT SET (set 0): material at 0, the five slots at 1-5, lights at 6 - the engine's arrangement, which is
    // also the one vine_params.glsl declares. The entries are filled in table order so a capacity constant's change
    // moves the layout with it instead of leaving an index behind.
    constexpr std::uint32_t       kContentBindingCount = 1U + kTextureSlots + 3U;
    VkDescriptorSetLayoutBinding content_bindings[kContentBindingCount]{};
    std::uint32_t                binding_index = 0U;
    content_bindings[binding_index].binding         = kMaterialBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
        VkDescriptorSetLayoutBinding& binding = content_bindings[binding_index++];
        binding.binding                       = kTextureBindingBase + slot;
        binding.descriptorType                = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount               = 1U;
        binding.stageFlags                    = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    content_bindings[binding_index].binding         = kLightsBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    // THE ENGINE'S SHADOW ABI (see kShadowMapBinding): a forward program declares both, so the layout offers both -
    // fragment stages only, which is where the engine's shading reads them.
    content_bindings[binding_index].binding         = kShadowMapBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    content_bindings[binding_index].binding         = kShadowBlockBinding;
    content_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    content_bindings[binding_index].descriptorCount = 1U;
    content_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;

    VkDescriptorSetLayoutCreateInfo layout_info{};
    layout_info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = binding_index;
    layout_info.pBindings    = content_bindings;
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->content_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE DRAW SET (set 1): the per-draw block at binding 0.
    VkDescriptorSetLayoutBinding draw_binding{};
    draw_binding.binding         = kDrawBinding;
    draw_binding.descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    draw_binding.descriptorCount = 1U;
    draw_binding.stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    layout_info.bindingCount = 1U;
    layout_info.pBindings    = &draw_binding;
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->draw_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE FULL-SCREEN SET (set 0 of a full-screen program): the source's colour attachments at 0..C-1 and its depth
    // picture at C (see ContentDraw::FullscreenSource), the lights at 6, and the SAME shadow pair the content set declares
    // at 7/8 - a full-screen pass whose fragment is the engine's forward shading states both, so the layout has to offer
    // them (see FrameScratch::buildFullscreenSet for what is bound there).
    constexpr std::uint32_t       kFullscreenBindingCount = detail::kFullscreenSamplerBindings + 3U;
    VkDescriptorSetLayoutBinding fullscreen_bindings[kFullscreenBindingCount]{};
    binding_index = 0U;
    for (std::uint32_t slot = 0; slot < detail::kFullscreenSamplerBindings; ++slot) {
        VkDescriptorSetLayoutBinding& binding = fullscreen_bindings[binding_index++];
        binding.binding                       = kFullscreenSamplerBindingBase + slot;
        binding.descriptorType                = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount               = 1U;
        binding.stageFlags                    = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    fullscreen_bindings[binding_index].binding         = kLightsBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    fullscreen_bindings[binding_index].binding         = kShadowMapBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    fullscreen_bindings[binding_index].binding         = kShadowBlockBinding;
    fullscreen_bindings[binding_index].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    fullscreen_bindings[binding_index].descriptorCount = 1U;
    fullscreen_bindings[binding_index].stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT;
    ++binding_index;
    layout_info.bindingCount = binding_index;
    layout_info.pBindings    = fullscreen_bindings;
    if (impl->table->vkCreateDescriptorSetLayout(impl->device, &layout_info, nullptr, &impl->fullscreen_set_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE CONTENT LAYOUT: set 0 + set 1, and the 128-byte camera push every built-in content stage reads.
    const VkDescriptorSetLayout content_sets[2]{ impl->content_set_layout, impl->draw_set_layout };
    VkPushConstantRange         push{};
    push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push.offset     = 0U;
    push.size       = sizeof(detail::PushRangeConstants);

    VkPipelineLayoutCreateInfo pipeline_info{};
    pipeline_info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_info.setLayoutCount         = 2U;
    pipeline_info.pSetLayouts            = content_sets;
    pipeline_info.pushConstantRangeCount = 1U;
    pipeline_info.pPushConstantRanges    = &push;
    if (impl->table->vkCreatePipelineLayout(impl->device, &pipeline_info, nullptr, &impl->content_pipeline_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE FULL-SCREEN LAYOUT: set 0 only (a full-screen program reads no camera push).
    pipeline_info.setLayoutCount         = 1U;
    pipeline_info.pSetLayouts            = &impl->fullscreen_set_layout;
    pipeline_info.pushConstantRangeCount = 0U;
    pipeline_info.pPushConstantRanges    = nullptr;
    if (impl->table->vkCreatePipelineLayout(impl->device, &pipeline_info, nullptr, &impl->fullscreen_pipeline_layout) != VK_SUCCESS) {
        impl->destroyAll();
        return false;
    }

    // THE SESSION'S PIPELINE CACHE - the driver's own deduplication, and where a serialised blob would go (backlog
    // T44 persists it). A previous session's blob is handed over here; a driver that REFUSES it gets ONE retry
    // without it, because a stale file is a slower start, never a lost session.
    VkPipelineCacheCreateInfo cache_info{};
    cache_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cache_info.initialDataSize = pipeline_cache_data.size();
    cache_info.pInitialData    = pipeline_cache_data.empty() ? nullptr : pipeline_cache_data.data();
    impl->preload_handed_      = cache_info.pInitialData != nullptr;
    if (impl->table->vkCreatePipelineCache(impl->device, &cache_info, nullptr, &impl->pipeline_cache) != VK_SUCCESS) {
        impl->pipeline_cache = VK_NULL_HANDLE;
        if (cache_info.pInitialData != nullptr) {
            impl->preload_refused_ = true;
            VkPipelineCacheCreateInfo cold{};
            cold.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
            if (impl->table->vkCreatePipelineCache(impl->device, &cold, nullptr, &impl->pipeline_cache) != VK_SUCCESS) {
                impl->pipeline_cache = VK_NULL_HANDLE;
            }
        }
    }

    if (!impl->images.create(table, device, allocator)) {
        impl->destroyAll();
        return false;
    }

    // The engine's full-screen vertex stage: the interface every full-screen fragment stage is written against.
    const vn::sptr<vn::graphics::ShaderProgram> fullscreen = vn::graphics::fullscreenVertexProgram();
    impl->fullscreen_vertex = fullscreen != nullptr ? fullscreen->description() : vn::sptr<const vn::graphics::ShaderProgramDescription>{};
    return impl->fullscreen_vertex != nullptr;
}

void ContentCaches::destroy() noexcept
{
    if (!impl) {
        return;
    }
    const Lock held = lock();
    impl->destroyAll();
}

bool ContentCaches::ready() const noexcept
{
    return impl->device != VK_NULL_HANDLE && impl->table != nullptr;
}

const VolkDeviceTable& ContentCaches::table() const noexcept
{
    return impl->table != nullptr ? *impl->table : impl->empty_table;
}

float ContentCaches::lineWidthLimit() const noexcept
{
    return impl->max_line_width;
}

std::uint32_t ContentCaches::uniformAlignment() const noexcept
{
    return impl->uniform_alignment;
}

VkDescriptorSetLayout ContentCaches::contentSetLayout() const noexcept
{
    return impl->content_set_layout;
}

VkDescriptorSetLayout ContentCaches::drawSetLayout() const noexcept
{
    return impl->draw_set_layout;
}

VkDescriptorSetLayout ContentCaches::fullscreenSetLayout() const noexcept
{
    return impl->fullscreen_set_layout;
}

VkPipelineLayout ContentCaches::contentPipelineLayout() const noexcept
{
    return impl->content_pipeline_layout;
}

VkPipelineLayout ContentCaches::fullscreenPipelineLayout() const noexcept
{
    return impl->fullscreen_pipeline_layout;
}

bool ContentCaches::planCommand(const vn::graphics::DrawItem&                  command,
                                  const vn::graphics::PassDraw&                       pass,
                                  const vn::sptr<const vn::graphics::ShaderProgramDescription>& default_program,
                                  const vn::graphics::RenderPassCompatibility& compatibility,
                                  FrameHead::DrawPlan&                                plan,
                                  ContentRefusal&                                     refusal,
                                  const Lock&                                         held,
                                  FrameBuilds&                                        builds)
{
    (void)held; // the type is the proof; an unheld lock cannot be built outside this class (see Lock)
    return impl->planCommand(command, pass, default_program, compatibility, plan, refusal, builds);
}

bool ContentCaches::planFullscreen(const vn::graphics::DrawPacket&              draw,
                                   const vn::graphics::PassDraw&                pass,
                                   const vn::graphics::RenderPassCompatibility& compatibility,
                                   FrameHead::DrawPlan&                         plan,
                                   ContentRefusal&                              refusal,
                                   const Lock&                                  held,
                                   FrameBuilds&                                 builds)
{
    (void)held; // see planCommand
    return impl->planFullscreen(draw, pass, compatibility, plan, refusal, builds);
}

ContentCaches::Lock ContentCaches::lock() const
{
    // COUNTED BEFORE BLOCKING, so the number says "a caller asked for the caches", not "a caller got in": a test that
    // asserts the count does not grow with draw packets must not depend on how long a concurrent holder took. A
    // caller that had to WAIT is counted too (see FrameLocking): the try says whether the lock was free, and the count
    // is the witness that a steady frame never waits for another frame's head.
    impl->acquisitions.fetch_add(1U, std::memory_order_relaxed);
    std::unique_lock<std::mutex> held(impl->lock, std::defer_lock);
    if (!held.try_lock()) {
        impl->waits.fetch_add(1U, std::memory_order_relaxed);
        held.lock();
    }
    return Lock(std::move(held));
}

std::uint64_t ContentCaches::lockAcquisitions() const noexcept
{
    return impl->acquisitions.load(std::memory_order_relaxed);
}

std::uint64_t ContentCaches::lockWaits() const noexcept
{
    return impl->waits.load(std::memory_order_relaxed);
}

std::uint64_t ContentCaches::pipelinesCreated() const noexcept

{
    const Lock held = lock();
    return impl->created_;
}

void ContentCaches::setCreationFeedback(const bool on) noexcept
{
    const Lock held = lock();
    impl->creation_feedback = on;
}

void ContentCaches::setRetirement(ContentImages::ParkFn park)
{
    const Lock held = lock();
    impl->park = park;
    // THE IMAGES FOLLOW THE SAME EVIDENCE: a released texture is dated against the same watermark a released stream is
    // (see ContentImages::setRetirement), which is what keeps one clock for "may this object go".
    impl->images.setRetirement(std::move(park));
}

std::uint64_t ContentCaches::pipelineCacheHits() const noexcept
{
    const Lock held = lock();
    return impl->cache_hits_;
}

bool ContentCaches::pipelineCachePreloadRefused() const noexcept
{
    const Lock held = lock();
    return impl->preload_refused_;
}

bool ContentCaches::pipelineCachePreloadHanded() const noexcept
{
    const Lock held = lock();
    return impl->preload_handed_;
}

std::vector<std::byte> ContentCaches::pipelineCacheBytes() const
{
    const Lock held = lock();
    std::vector<std::byte> bytes;
    if (impl->pipeline_cache == VK_NULL_HANDLE || impl->table == nullptr || impl->device == VK_NULL_HANDLE) {
        return bytes;
    }

    // TWO CALLS, the standard Vulkan shape: the first answers the size, the second the bytes. A cache that reports no
    // size has nothing to persist, which is not a failure (a session that built no pipeline).
    std::size_t size = 0U;
    if (impl->table->vkGetPipelineCacheData(impl->device, impl->pipeline_cache, &size, nullptr) != VK_SUCCESS || size == 0U) {
        return bytes;
    }
    bytes.resize(size);
    if (impl->table->vkGetPipelineCacheData(impl->device, impl->pipeline_cache, &size, bytes.data()) != VK_SUCCESS) {
        bytes.clear();
        return bytes;
    }
    bytes.resize(size); // the driver may answer fewer bytes than the first call promised
    return bytes;
}

ContentCaches::Progress ContentCaches::progress() const
{
    const Lock held = lock();
    return impl->progressLocked();
}

ContentImages::Progress ContentCaches::imageProgress() const
{
    const Lock held = lock();
    return impl->images.progress();
}

ContentCaches::Numbers ContentCaches::numbers() const
{
    const Lock held = lock();
    Numbers    out;
    out.content = impl->progressLocked();
    out.images  = impl->images.progress();
    return out;
}

void ContentCaches::setMaxAnisotropy(const float max_anisotropy) noexcept
{
    const Lock held = lock();
    impl->images.setMaxAnisotropy(max_anisotropy);
}

void ContentCaches::setMaxTextureExtent(const std::uint32_t max_extent) noexcept
{
    const Lock held = lock();
    impl->images.setMaxTextureExtent(max_extent);
}

void ContentCaches::setMaxSamplerLodBias(const float max_lod_bias) noexcept
{
    const Lock held = lock();
    impl->images.setMaxSamplerLodBias(max_lod_bias);
}

void ContentCaches::setMaxSamplerCount(const std::uint32_t max_samplers) noexcept
{
    const Lock held = lock();
    impl->images.setMaxSamplerCount(max_samplers);
}

bool ContentCaches::hasPendingUploads(const ContentImages::BatchId batch) const
{
    const Lock held = lock();
    return impl->images.hasPendingUploads(batch);
}

bool ContentCaches::releaseTexture(const vn::graphics::Texture& texture)
{
    const Lock held = lock();
    return impl->images.releaseTexture(texture);
}

void ContentCaches::setLineWidthLimit(const float max_line_width) noexcept
{
    const Lock held = lock();
    impl->max_line_width = max_line_width >= 1.0F ? max_line_width : 1.0F;
}

std::size_t ContentCaches::releaseGeometry(const vn::sptr<const vn::graphics::GeometryDescription>& description)
{
    const Lock held = lock();
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || description == nullptr) {
        return 0;
    }
    // THE KEY IS THE VALUE'S OWN IDENTITY (`ref()`), read from the LIVE description the host named: the release answers
    // for what the object left, not for what it moved on to (see `cachedDescription()`, `D8`).
    const vn::graphics::ContentRef ref    = description->ref();
    const auto                     found  = impl->geometries.find(ref);
    if (found == impl->geometries.end()) {
        // THE KEY IS FORGOTTEN EVEN WHEN NOTHING WAS RESIDENT (F4): after an announcement the table must agree with the
        // cache, or the next frame would find a key it may not claim. A claim still in flight over it becomes stale and
        // cannot resurrect what the host let go (see ResidencyClaims::forget).
        (void)impl->residence.forget(ref);
        return 0; // nothing was resident: already released
    }
    // A GEOMETRY RELEASE NAMES BYTES TOO (see `dropUploads`): the shape's channels and primitives ARE the buffers this
    // content reads, so the announcement takes those uploads away and every OTHER geometry that shares them is
    // re-pointed at a hole - which is what lets the residency row drop now and the next frame upload exactly what left.
    // A frame still recording keeps what it resolved (the replaced entries keep the shares).
    for (const vn::graphics::GeometryChannel& channel : description->channels()) {
        if (channel.channel.values != nullptr) {
            (void)impl->dropUploads(channel.channel.values.get());
        }
    }
    for (const vn::graphics::Primitive& primitive : description->primitives()) {
        if (primitive.indices.values != nullptr) {
            (void)impl->dropUploads(primitive.indices.values.get());
        }
        // A PRIMITIVE'S OWN INSTANCE SLICE IS ONE OF THE SHAPE'S BUFFERS (`Primitive::instance_transforms`; the engine
        // copies it onto each draw, see DrawListBake). A slice a DRAW carries instead is a draw argument and stays -
        // the division `vk-backend.md` 2.5 states for every upload, and the reason this loop names the shape and not
        // the commands a frame happened to record.
        if (primitive.instance_transforms.values != nullptr) {
            (void)impl->dropUploads(primitive.instance_transforms.values.get());
        }
    }
    // THE ENTRY LEAVES LAST, so nothing this call did is undone by its own withdrawal.
    (void)impl->withdrawGeometry(found);
    return 1;
}

std::size_t ContentCaches::releaseProgram(const vn::sptr<const vn::graphics::ShaderProgramDescription>& description)
{
    const Lock held = lock();
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || description == nullptr) {
        return 0;
    }
    // THE ONE WITHDRAWAL BODY IS THE CACHE'S (see Impl::withdrawProgram): this verb and the frame-end sweep that ends a
    // revision nobody holds any more must not answer "when does a program leave" twice. The host's description is LIVE
    // here (the caller just read it off the object), so its identity is read here and travels to the withdrawal.
    return impl->withdrawProgram(description->ref());
}

std::size_t ContentCaches::releaseStreams(const void* buffer)
{
    const Lock held = lock();
    if (impl->device == VK_NULL_HANDLE || impl->table == nullptr || buffer == nullptr) {
        return 0;
    }

    // THE HOST NAMED BYTES: every upload of this buffer leaves, and every geometry that binds one is re-pointed at a
    // hole (see dropUploads). A frame still recording keeps what it resolved.
    std::size_t dropped = impl->dropUploads(buffer);
    return dropped;
}

void ContentCaches::resolveTextures(const vn::sptr<const vn::graphics::MaterialDescription>& material,
                                    const VkCommandBuffer                          commands,
                                    FrameHead&                                     head,
                                    FrameHead::DrawPlan&                           plan,
                                    ContentRefusal&                                refusal,
                                    const Lock&                                    held,
                                    const ContentImages::BatchId                   batch,
                                    FrameBuilds&                                   builds,
                                    RecordingTally*                                tally)
{
    (void)held;
    plan.slots = {};
    // THE STAND-IN FIRST: it is what an absent slot binds, and its own copy has to be recorded before any rendering
    // begins - which is where this runs (the frame head, or a warm-up's transfer batch). The stand-in
    // and the two samplers are the same for every call of one frame, so they land on the HEAD, not on the plan.
    vn::String why;
    if (commands != VK_NULL_HANDLE) {
        const ContentImages::TextureView stand_in = impl->images.ensureFallback(commands, batch, &why, tally);
        // THE STAND-IN IS A SHARED CONSTANT, BUT THE FRAME THAT BOUND IT STILL KEEPS IT: a batch that failed on another
        // driver drops and rebuilds the stand-in (see batchAbandoned), and this frame's plan names the view it resolved.
        builds.borrow(stand_in.owner);
    }
    head.fallback_view      = impl->images.fallbackView();
    head.fallback_cube_view = impl->images.fallbackCubeView();
    head.fallback_sampler   = impl->images.fallbackSampler();
    const VkImageView base_fallback = plan.variant.cube_texcoord ? head.fallback_cube_view : head.fallback_view;
    for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
        plan.slots[slot].view    = slot == kBaseColorSlot ? base_fallback : head.fallback_view;
        plan.slots[slot].sampler = head.fallback_sampler;
    }
    vn::String shadow_why;
    head.shadow_sampler = impl->images.samplerFor(detail::kShadowSampler, &shadow_why);
    if (head.shadow_sampler == VK_NULL_HANDLE && !shadow_why.empty()) {
        // THE SHADOW SAMPLER IS THE ONE INTERNAL STATE THIS CACHE CREATES, so a refusal (the device's ceiling, reached
        // before a host state was) is named here: the recorder falls back to the default sampler, which is a stated
        // state but not the one the shadow map is meant to be read with.
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped, contentRefusalCode(ContentRefusalCause::SamplerSkipped), std::move(shadow_why));
    }
    if (material == nullptr) {
        return;
    }
    const vn::graphics::MaterialParameters& values = material->values();
    const auto refuse_slot = [&refusal](vn::String text) {
        refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                       contentRefusalCode(ContentRefusalCause::MaterialTextureSkipped),
                       std::move(text));
    };
    for (std::uint32_t slot = 0; slot < kTextureSlots; ++slot) {
        FrameHead::SlotBinding& binding = plan.slots[slot];
        const vn::graphics::TextureSlotBinding& named = values.textures[slot];
        if (named.texture == nullptr) {
            continue;
        }
        // THE SLOT CONTRACT (graphics-material.md §2.9): the slot's identity owns the sampler kind and the transfer
        // function. Only BaseColor may carry a cube map; the other four slots are 2D. BaseColor and Emissive are
        // colour slots (sRGB formats, hardware-decoded); the three data slots are linear. A violation clears the
        // presence bit (the shader's constant fallback) and reports once per episode through the existing
        // MaterialTextureSkipped code, never binding a mismatched descriptor. The kind and format are fixed at
        // texture construction, so they are checked before completeness: a texture still being filled already obeys
        // or violates the slot contract.
        const SlotContract contract = slotContractOf(static_cast<vn::graphics::TextureSlot>(slot));
        if (!contract.allows_cube && named.texture->kind() != vn::graphics::Texture::Kind::D2) {
            refuse_slot(vn::String::fromUtf8("vk: material slot " + std::string(contract.name) + " must be a 2D texture but names a "
                                             + vn::graphics::Texture::kindName(named.texture->kind())
                                             + " texture; the slot samples its constant fallback"));
            continue;
        }
        if (vn::imaging::isSrgbFormat(named.texture->format()) != contract.wants_srgb) {
            refuse_slot(vn::String::fromUtf8("vk: material slot " + std::string(contract.name) + " expects a "
                                             + (contract.wants_srgb ? "sRGB" : "linear") + " pixel format but names "
                                             + vn::imaging::formatName(named.texture->format())
                                             + "; the slot samples its constant fallback"));
            continue;
        }
        if (!named.texture->isComplete()) {
            continue; // absent until its faces are filled
        }
        vn::String upload_why;
        if (!bindUploadedTexture(impl->images, named.texture, commands, batch, binding, builds, tally, &upload_why)) {
            refuse_slot(upload_why.empty() ? vn::String(u8"vk: a material texture could not be uploaded") : std::move(upload_why));
            continue;
        }
        applySlotSampler(impl->images, named.sampler, binding, refusal);
    }
}

void ContentCaches::resolveImports(std::span<const vn::graphics::ImageSource> inputs,
                                   const VkCommandBuffer                        commands,
                                   FrameHead&                                   head,
                                   FrameHead::DrawPlan&                         plan,
                                   ContentRefusal&                              refusal,
                                   const Lock&                                  held,
                                   const ContentImages::BatchId                 batch,
                                   FrameBuilds&                                 builds,
                                   RecordingTally*                              tally)
{
    (void)held;
    plan.import_count = 0;
    for (const vn::graphics::ImageSource& input : inputs) {
        if (!input.isImported() || input.texture == nullptr) {
            continue; // a produced input's binding is the source's picture set, which the recorder assembles
        }
        // THE SPAN IS THE CAP (see the header): a full-screen set offers kFullscreenSamplerBindings sampler
        // bindings in total, so more declarations than that have no binding whatever the source's picture set is.
        if (plan.import_count == plan.imports.size()) {
            refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                           contentRefusalCode(ContentRefusalCause::FullscreenImportSkipped),
                           vn::String(u8"vk: a full-screen pass declares more imported textures than the full-screen ABI's "
                                      u8"sampler span holds; the extra bindings sample the 1x1 stand-in"));
            break;
        }
        FrameHead::SlotBinding& binding = plan.imports[plan.import_count];
        binding                         = FrameHead::SlotBinding{};
        binding.view                    = head.fallback_view;
        binding.sampler                 = head.fallback_sampler;
        // AN INCOMPLETE TEXTURE IS AN ABSENT SLOT (the material path's rule): not ready yet is not an error, and a
        // texture with no pixels has nothing to upload.
        if (input.texture->isComplete() && commands != VK_NULL_HANDLE) {
            vn::String upload_why;
            if (bindUploadedTexture(impl->images, input.texture, commands, batch, binding, builds, tally, &upload_why)) {
                if (input.sampler.has_value()) {
                    applySlotSampler(impl->images, *input.sampler, binding, refusal);
                }
            }
            else {
                refusal.refuse(vn::graphics::DiagnosticCategory::ContentSkipped,
                               contentRefusalCode(ContentRefusalCause::FullscreenImportSkipped),
                               upload_why.empty() ? vn::String(u8"vk: an imported texture of a full-screen pass could not be uploaded")
                                                  : std::move(upload_why));
            }
        }
        ++plan.import_count;
    }
}

void ContentCaches::endFrame(const ContentImages::BatchId batch, const bool completed) noexcept
{
    const Lock held = lock();
    if (impl->device != VK_NULL_HANDLE && impl->table != nullptr) {
        // TWO OUTCOMES, ONE PLACE THEY MEET (see the header): a batch whose fence was waited on publishes what it
        // copied, a batch that never reached the queue publishes nothing.
        if (completed) {
            impl->images.batchCompleted(batch);
        }
        else {
            impl->images.batchAbandoned(batch);
        }
        // AND THE OWNERSHIP A FRAME'S END SETTLES (see the header): an entry that HOLDS ITS KEY ends once that key has
        // no other holder, because nobody left can name it. One rule, five tables - a stream holds the `Buffer` its key
        // is the address of, a geometry entry the shape it describes, a program entry the program revision (with its
        // pipelines), a texture entry the texture. The batch's outcome does not enter it: holdings are a host fact, not a
        // submission's.
        //
        // GEOMETRIES BEFORE STREAMS, because withdrawing a geometry entry drops the bindings that keep its uploads
        // alive: doing it in this order lets a stream whose only reader left be collected in THIS frame end (the
        // report a host reads after the frame then says what it means).
        impl->sweepUnheldGeometries();
        impl->sweepUnheldStreams();
        impl->sweepUnheldPrograms();
        impl->images.sweepUnheldTextures();
    }
}

ResidencyClaims& ContentCaches::residence() noexcept
{
    return impl->residence;
}

const ResidencyClaims& ContentCaches::residence() const noexcept
{
    return impl->residence;
}

VN_BACKEND_VK_NS_END

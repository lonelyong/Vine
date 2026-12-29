#include <vine/backend_vk/internal/TargetObjects.hpp>

#include <cstdint>
#include <cstring>

#include <vine/backend_vk/internal/BarrierPlan.hpp>
#include <vine/backend_vk/internal/ImageResource.hpp>
#include <vine/backend_vk/internal/StateMapping.hpp>

VN_BACKEND_VK_NS_BEGIN

bool TargetObjects::built() const noexcept
{
    // A DEPTH-ONLY TARGET (a shadow map) has every object too: it simply owns no colour view. A target with NEITHER
    // attachment is the one shape that is not built.
    const bool attachments = colors.pictureViews().size() == colorCount() &&
                             (!colors.pictureViews().empty() || hasDepth());
    // A MULTISAMPLED target is not built without its sample buffers: the rendering instance draws into those and
    // resolves them, so a target that lost them has nothing to draw into whatever its resolve images say.
    const bool sample_buffers = !isMultisampled() || colors.sampleViews().size() == colorCount();
    // ... and a multisampled depth DECLARED READABLE is not built without its resolve picture: the instance resolves
    // into that one, and it is the image a shader samples (see depthPicture). An unread depth has no picture to miss.
    const bool depth_picture = !resolvesDepth() || hasDepthResolve();
    // A BORROWED depth has no images of its own to check: what it needs is the LENDER's RECORD - the image a barrier
    // names, the view the pass attaches and the layout that image is in all belong to it (see TargetTable::ensure).
    // The observation is weak: a released lender the park has destroyed leaves this set unbuilt.
    const std::shared_ptr<TargetObjects> lender        = borrowsDepth() ? depthLender() : std::shared_ptr<TargetObjects>{};
    const bool                           borrowed_picture = !borrowsDepth() || (lender != nullptr && lender->built());
    return attachments && sample_buffers && depth_picture && borrowed_picture;
}

VkFormat colorFormatOf(const vn::graphics::RenderTarget::ColorFormat format) noexcept
{
    using ColorFormat = vn::graphics::RenderTarget::ColorFormat;
    switch (format) {
    case ColorFormat::RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
    case ColorFormat::RGBA16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case ColorFormat::RGBA32F: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ColorFormat::R8: return VK_FORMAT_R8_UNORM;
    case ColorFormat::RG8: return VK_FORMAT_R8G8_UNORM;
    case ColorFormat::R16F: return VK_FORMAT_R16_SFLOAT;
    case ColorFormat::RG16F: return VK_FORMAT_R16G16_SFLOAT;
    case ColorFormat::R32F: return VK_FORMAT_R32_SFLOAT;
    case ColorFormat::RG32F: return VK_FORMAT_R32G32_SFLOAT;
    }
    return VK_FORMAT_UNDEFINED;
}

std::string_view colorFormatName(const vn::graphics::RenderTarget::ColorFormat format) noexcept
{
    using ColorFormat = vn::graphics::RenderTarget::ColorFormat;
    switch (format) {
    case ColorFormat::RGBA8: return "RGBA8";
    case ColorFormat::RGBA16F: return "RGBA16F";
    case ColorFormat::RGBA32F: return "RGBA32F";
    case ColorFormat::R8: return "R8";
    case ColorFormat::RG8: return "RG8";
    case ColorFormat::R16F: return "R16F";
    case ColorFormat::RG16F: return "RG16F";
    case ColorFormat::R32F: return "R32F";
    case ColorFormat::RG32F: return "RG32F";
    }
    return "unknown";
}

std::uint32_t colorTargetFeatures() noexcept
{
    // THE USES `buildTarget` GIVES A COLOUR IMAGE, as the feature bits that must back them: drawn into, sampled by a
    // later pass, copied by a readback. Requiring all three is what makes "a built target can be read back" true
    // rather than hoped for.
    return VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
}

bool supportsColorTarget(const std::uint32_t optimal_tiling_features) noexcept
{
    // ONE MISSING BIT is one use the format cannot serve - a pipeline that cannot draw into it, a sampler that cannot
    // read it, or a copy that cannot fetch it - so a partial answer is not a target.
    return (optimal_tiling_features & colorTargetFeatures()) == colorTargetFeatures();
}

std::uint32_t buildableColorFormats(const VkPhysicalDevice physical) noexcept
{
    std::uint32_t buildable = 0U;
    if (physical == VK_NULL_HANDLE) {
        return buildable;
    }
    for (const vn::graphics::RenderTarget::ColorFormat format : kColorFormats) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(physical, colorFormatOf(format), &properties);
        if (supportsColorTarget(properties.optimalTilingFeatures)) {
            buildable |= 1U << static_cast<std::uint32_t>(format);
        }
    }
    return buildable;
}

VkFormat depthFormatOf(const vn::graphics::RenderTarget::DepthFormat format) noexcept
{
    using DepthFormat = vn::graphics::RenderTarget::DepthFormat;
    switch (format) {
    case DepthFormat::D16: return VK_FORMAT_D16_UNORM;
    case DepthFormat::D24: return VK_FORMAT_D24_UNORM_S8_UINT;
    case DepthFormat::D32: return VK_FORMAT_D32_SFLOAT; // Vulkan has no unsigned-integer depth format
    case DepthFormat::D32F: return VK_FORMAT_D32_SFLOAT;
    }
    return VK_FORMAT_UNDEFINED;
}

VkImageAspectFlags depthAspectMask(const VkFormat format) noexcept
{
    if (format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    return VK_IMAGE_ASPECT_DEPTH_BIT;
}

namespace
{

/**
 * @brief Destroys the images and views, KEEPING the shape.
 *
 * @details
 * - The extent-bound half of a target (see the header's shape-vs-extent split): a resize replaces exactly this and
 *   must not touch what pipelines were keyed by.
 * - Both halves of a multisampled attachment go: the sample buffers are no more reusable than the resolve images they
 *   were built with (they share one sample count, which is part of the shape).
 *
 * @param table     The device's entry points (volk table).
 * @param device    The logical device.
 * @param allocator The device's memory pool (the slices are given back to it).
 * @param images    The record to strip.
 */
void destroyAttachments(const VolkDeviceTable& table, const VkDevice device, MemoryAllocator& allocator, TargetObjects& images) noexcept
{
    if (device == VK_NULL_HANDLE) {
        return;
    }
    if (DepthAttachment::Owned* owned = images.depth.owned(); owned != nullptr) {
        detail::destroyImageView(table, device, owned->resolve_view);
        detail::destroyImage(table, device, allocator, owned->resolve, owned->resolve_memory);
        detail::destroyImageView(table, device, owned->view);
        detail::destroyImage(table, device, allocator, owned->image, owned->memory);
        images.depth.clear();
    }
    for (VkImageView& view : images.colors.sampleViews()) {
        detail::destroyImageView(table, device, view);
    }
    std::span<VkImage>      sample_images = images.colors.sampleImages();
    std::span<MemorySlice>  sample_memory = images.colors.sampleMemory();
    for (std::size_t index = 0; index < sample_images.size(); ++index) {
        detail::destroyImage(table, device, allocator, sample_images[index], sample_memory[index]);
    }
    for (VkImageView& view : images.colors.pictureViews()) {
        detail::destroyImageView(table, device, view);
    }
    std::span<VkImage>     picture_images = images.colors.pictureImages();
    std::span<MemorySlice> picture_memory = images.colors.pictureMemory();
    for (std::size_t index = 0; index < picture_images.size(); ++index) {
        detail::destroyImage(table, device, allocator, picture_images[index], picture_memory[index]);
    }
    // LAYOUT RECORDS GO WITH THE IMAGES THEY DESCRIBE. A borrowed depth keeps its edge: it names the lender's picture,
    // not an image this record owns, and a resize of a borrower rebuilds only its colour attachments.
    images.colors.clear();
}

/**
 * @brief Creates the images and their views for `images.desc`.
 *
 * @details
 * - A MULTISAMPLED shape creates the sample buffers FIRST and then their resolve images: the rendering instance draws
 *   into the former and resolves into the latter, so both exist before a pass names them.
 * - The sample buffers ask for no SAMPLED or TRANSFER_SRC usage: nothing samples them and nothing copies them, and
 *   asking for a capability nothing uses would only widen what the driver has to allocate.
 * - On failure the partial objects are destroyed before answering false.
 *
 * @param table     The device's entry points (volk table).
 * @param device    The logical device.
 * @param allocator The device's memory pool.
 * @param images    The record to fill.
 * @return true when every attachment object exists.
 */
[[nodiscard]] bool createAttachments(const VolkDeviceTable& table,
                                     const VkDevice         device,
                                     MemoryAllocator&       allocator,
                                     TargetObjects&          images,
                                     ResourceTokens*         tokens)
{
    const auto width  = static_cast<std::uint32_t>(images.desc.width);
    const auto height = static_cast<std::uint32_t>(images.desc.height);
    // A SHAPE THAT CANNOT BE RENDERED IS NOT BUILT: no extent, no attachment at all, or more colour attachments than
    // `maxColorAttachments` may ever allow (the recorder's attachment-info array is a stack value of that size - see
    // `kMaxColorAttachments`). `TargetTable::ensure` names the last case before it gets here; this is the belt.
    if (images.desc.width <= 0 || images.desc.height <= 0 || (images.colorCount() == 0U && !images.hasDepth()) ||
        images.colorCount() > kMaxColorAttachments) {
        return false;
    }

    const VkSampleCountFlagBits sample_count = StateMapping::sampleCount(images.samples());
    const bool                  resolved     = images.isMultisampled();

    detail::ImageSpec image_spec{};
    image_spec.width   = width;
    image_spec.height  = height;
    image_spec.usage   = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image_spec.samples = VK_SAMPLE_COUNT_1_BIT;

    const auto create_attachment_view = [&](const VkImage image, const VkFormat format, const VkImageAspectFlags aspect, VkImageView& view) {
        detail::ImageViewSpec view_spec{};
        view_spec.image  = image;
        view_spec.format = format;
        view_spec.aspect = aspect;
        return detail::createImageView(table, device, view_spec, view);
    };

    images.colors.resizePictures(images.colorCount());
    images.colors.resizeSamples(resolved ? images.colorCount() : 0U);

    // THE SAMPLE BUFFERS, when the shape asks for them: one per colour attachment, at the shape's sample count.
    if (resolved) {
        image_spec.samples = sample_count;
        image_spec.usage   = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        std::span<VkImage>       sample_images = images.colors.sampleImages();
        std::span<MemorySlice>   sample_memory = images.colors.sampleMemory();
        std::span<VkImageView>   sample_views  = images.colors.sampleViews();
        std::span<ResourceToken> sample_tokens = images.colors.sampleTokens();
        for (std::size_t index = 0; index < images.colorCount(); ++index) {
            image_spec.format = images.colorFormat(index);
            if (detail::createImage(table, device, allocator, image_spec, sample_images[index], sample_memory[index]) !=
                    detail::ImageCreateError::None ||
                !create_attachment_view(sample_images[index], image_spec.format, VK_IMAGE_ASPECT_COLOR_BIT, sample_views[index])) {
                destroyAttachments(table, device, allocator, images);
                return false;
            }
            sample_tokens[index] = tokens != nullptr ? tokens->mint() : ResourceToken{};
        }
        image_spec.samples = VK_SAMPLE_COUNT_1_BIT;
        image_spec.usage   = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    }

    // THE PICTURES: drawn into directly on a single-sampled target, RESOLVED into on a multisampled one.
    {
        std::span<VkImage>       picture_images = images.colors.pictureImages();
        std::span<MemorySlice>   picture_memory = images.colors.pictureMemory();
        std::span<VkImageView>   picture_views  = images.colors.pictureViews();
        std::span<ResourceToken> picture_tokens = images.colors.pictureTokens();
        for (std::size_t index = 0; index < images.colorCount(); ++index) {
            image_spec.format = images.colorFormat(index);
            if (detail::createImage(table, device, allocator, image_spec, picture_images[index], picture_memory[index]) != detail::ImageCreateError::None ||
                !create_attachment_view(picture_images[index], image_spec.format, VK_IMAGE_ASPECT_COLOR_BIT, picture_views[index])) {
                destroyAttachments(table, device, allocator, images);
                return false;
            }
            picture_tokens[index] = tokens != nullptr ? tokens->mint() : ResourceToken{};
        }
    }

    // A BORROWED DEPTH IS NEVER CLEARED: the image already holds what the LENDER's pass wrote, and that picture is the
    // whole reason this target borrows. So every pass LOADs it (see `beginPass`), and the borrower owns no depth image
    // of its own. An owned depth is built into a local value and installed only after every object exists, so a failed
    // build never leaves a partially-null owned state on the record.
    if (!images.borrowsDepth() && images.hasDepth()) {
        DepthAttachment::Owned owned{};
        const auto             destroy_owned = [&] {
            detail::destroyImageView(table, device, owned.resolve_view);
            detail::destroyImage(table, device, allocator, owned.resolve, owned.resolve_memory);
            detail::destroyImageView(table, device, owned.view);
            detail::destroyImage(table, device, allocator, owned.image, owned.memory);
        };
        image_spec.format  = images.depthFormat();
        // A MULTISAMPLED depth is a DRAW target only (the API forbids sampling or copying it); the single-sample one
        // IS the picture, and it carries the same pair the colour pictures carry: SAMPLED (the shadow path reads it -
        // see FrameDriver::resolveShadowSource) and TRANSFER_SRC (a readDepthImage copy reads it).
        image_spec.usage   = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                           (resolved ? 0U : (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
        image_spec.samples = sample_count;
        if (detail::createImage(table, device, allocator, image_spec, owned.image, owned.memory) != detail::ImageCreateError::None ||
            !create_attachment_view(owned.image, image_spec.format, VK_IMAGE_ASPECT_DEPTH_BIT, owned.view)) {
            destroy_owned();
            destroyAttachments(table, device, allocator, images);
            return false;
        }
        owned.view_token = tokens != nullptr ? tokens->mint() : ResourceToken{};

        // THE DEPTH PICTURE of a multisampled target: the resolve attachment (see TargetObjects::depthPicture). It
        // exists only when the depth is DECLARED READABLE (TargetDesc::sampled_depth): the picture keeps every
        // capability a single-sample depth attachment used to have - DEPTH_STENCIL_ATTACHMENT (the pass resolves into
        // it, a borrower attaches it), SAMPLED (a shader samples it) and TRANSFER_SRC (a readback copies it) - at one
        // sample per texel. A picture nobody reads keeps its sample buffer and creates nothing here.
        if (resolved && images.desc.sampled_depth) {
            image_spec.samples = VK_SAMPLE_COUNT_1_BIT;
            image_spec.usage   = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            if (detail::createImage(table, device, allocator, image_spec, owned.resolve, owned.resolve_memory) != detail::ImageCreateError::None ||
                !create_attachment_view(owned.resolve, image_spec.format, VK_IMAGE_ASPECT_DEPTH_BIT, owned.resolve_view)) {
                destroy_owned();
                destroyAttachments(table, device, allocator, images);
                return false;
            }
            owned.resolve_view_token = tokens != nullptr ? tokens->mint() : ResourceToken{};
        }
        images.depth.setOwned(owned);
    }

    // THE LAYOUT RECORDS ARE BORN WITH THE IMAGES, one per image, all UNDEFINED: `resizePictures` / `resizeSamples`
    // initialised them together with the columns, and an owned depth starts Undefined by construction.
    return true;
}

} // namespace

void TargetObjects::beginPass(const VolkDeviceTable&     table,
                              const VkCommandBuffer      commands,
                              const PassAttachmentOps&   ops,
                              const bool                 last_writer,
                              BarrierTally* const        tally)
{
    // TRANSCRIPTION, NOT DERIVATION: every layout below is the record of the image it names. The only decisions taken
    // here are which image plays which role, and those are shape facts (`isMultisampled`, `hasDepth`, `hasDepthResolve`)
    // plus ONE frame fact: whether THIS pass is the one that resolves the sample buffers (see resolvesSampleBuffers).
    const bool resolve_here = resolvesSampleBuffers(isMultisampled(), last_writer);
    PassAttachmentSet attachments{};
    attachments.extent = VkExtent2D{ static_cast<std::uint32_t>(width()), static_cast<std::uint32_t>(height()) };
    // RENDERING WRITES THE SAMPLE BUFFERS when the shape resolves; the pictures are the resolve targets of the pass
    // that RESOLVES - the frame's last writer (an earlier pass' samples are loaded by the next one, so it must not
    // resolve or discard them).
    const ColorAttachments& color_attachments = colors;
    if (isMultisampled()) {
        attachments.color = PassRole{ color_attachments.sampleImages(), color_attachments.sampleViews(), color_attachments.sampleLayouts() };
        if (resolve_here) {
            attachments.picture =
              PassRole{ color_attachments.pictureImages(), color_attachments.pictureViews(), color_attachments.pictureLayouts() };
        }
    }
    else {
        attachments.color = PassRole{ color_attachments.pictureImages(), color_attachments.pictureViews(), color_attachments.pictureLayouts() };
    }
    // A SET WITH NO DEPTH ATTACHMENT HAS NO DEPTH IMAGE TO STATE: the role stays absent rather than naming an image that
    // does not exist, and no depth record is written for it below (a colour-only target is an ordinary off-screen
    // target). The resolve picture is a SECOND image, so it is a role of its own.
    if (hasDepth()) {
        attachments.depth      = PassImage{ depthAttachmentImage(), depthAttachmentView(), depthAttachmentLayout() };
        attachments.depth_aspect = depthAspectMask(depthFormat());
    }
    if (resolve_here && hasDepthResolve()) {
        const DepthAttachment::Owned* owned = depth.owned();
        attachments.depth_picture           = PassImage{ owned->resolve, owned->resolve_view, depthPictureLayout() };
    }

    // A BORROWED DEPTH IS ALWAYS LOADED AND STORED: the image is the LENDER's, and the depth it holds is the whole
    // reason this target borrows it - clearing it would erase another pass' depth, and discarding it would erase the
    // result the lender still needs. The pass' own policy describes THIS set's attachments, so this is the one place
    // that overrides it (the shape rules already make a borrowing target single-sampled, so its own depth never exists
    // to be cleared).
    PassAttachmentOps effective = ops;
    if (borrowsDepth()) {
        effective.depth.load  = vn::graphics::LoadOp::Load;
        effective.depth.store = vn::graphics::StoreOp::Store;
    }

    beginRendering(table, commands, attachments, effective, tally);
    // THE PASS HAS NOW WRITTEN THEM, in command order (see the header): every image rendering writes - and every resolve
    // target, which the instance writes through - is in the attachment layout from here on. That is one statement per
    // IMAGE, which is why a single-sampled depth does not need a second, contradicting one.
    for (ImageLayout& layout : colors.sampleLayouts()) {
        layout = ImageLayout::ColorAttachment;
    }
    // THE PICTURES ARE WRITTEN ONLY BY THE RESOLVING PASS: on a multisampled set an earlier pass attaches the sample
    // buffers alone, so its record must keep saying where the picture really is (a barrier from a layout it never had
    // would be the defect this record exists to prevent).
    if (resolve_here || !isMultisampled()) {
        for (ImageLayout& layout : colors.pictureLayouts()) {
            layout = ImageLayout::ColorAttachment;
        }
    }
    // THE DEPTH RECORDS FOLLOW THE IMAGES THE SET HAS: a colour-only target has none, a borrower's belong to the lender
    // (the setters know - see the header), and a multisampled target keeps its sample buffer and its picture apart.
    if (hasDepth()) {
        setDepthAttachmentLayout(ImageLayout::DepthAttachment);
        if (resolve_here || !isMultisampled()) {
            setDepthPictureLayout(ImageLayout::DepthAttachment);
        }
    }
    fresh.store(false, std::memory_order_relaxed);
}

void TargetObjects::endPass(const VolkDeviceTable& table, const VkCommandBuffer commands) const noexcept
{
    endRendering(table, commands);
}

bool TargetObjects::transitionDepthPicture(const VolkDeviceTable& table,
                                          const VkCommandBuffer  commands,
                                          const ImageLayout      to,
                                          BarrierTally* const  tally) noexcept
{
    const VkImage    picture = depthPicture();
    const ImageLayout from    = depthPictureLayout();
    if (picture == VK_NULL_HANDLE || from == to) {
        return false; // nothing to move (a borrower owns no picture; an equal record needs no barrier)
    }
    recordBarrier(table,
                  commands,
                  barrierBetween(picture, stateOf(from), stateOf(to), depthAspectMask(depthFormat())),
                  tally);
    setDepthPictureLayout(to);
    return true;
}

void TargetObjects::resetLayouts() noexcept
{
    std::fill(colors.sampleLayouts().begin(), colors.sampleLayouts().end(), ImageLayout::Undefined);
    std::fill(colors.pictureLayouts().begin(), colors.pictureLayouts().end(), ImageLayout::Undefined);
    // THE DEPTH HALF MAY BELONG TO ANOTHER RECORD (a borrowed depth is the LENDER's picture), and this rewind runs for
    // a failure that never reached the queue: only THIS set's images move. The lender's record is logged and restored by
    // the frame body before/around the borrowed pass (see FrameDriver::executeFrame), because clearing it here would
    // discard a picture the lender wrote. A lender's colour attachments were never written by this set and keep their
    // records.
    if (!borrowsDepth()) {
        setDepthAttachmentLayout(ImageLayout::Undefined);
        setDepthPictureLayout(ImageLayout::Undefined);
    }
    fresh.store(true, std::memory_order_relaxed);
}

bool buildTarget(const VolkDeviceTable& table,
                 const VkDevice device,
                 MemoryAllocator& allocator,
                 TargetObjects& images,
                 ResourceTokens* tokens)
{
    if (images.desc.width <= 0 || images.desc.height <= 0 || (images.colorCount() == 0U && !images.hasDepth()) ||
        images.colorCount() > kMaxColorAttachments) {
        return false;
    }

    // NO RENDER PASS TO BUILD: the attachments' formats are the shape, and a pass states its load ops on the command
    // buffer (see DynamicRendering). Nothing here depends on the extent, which is why a resize keeps every pipeline.
    if (!createAttachments(table, device, allocator, images, tokens)) {
        destroyTarget(table, device, allocator, images);
        return false;
    }
    images.fresh.store(true, std::memory_order_relaxed);
    return true;
}

bool resizeTarget(const VolkDeviceTable& table,
                  const VkDevice device,
                  MemoryAllocator& allocator,
                  TargetObjects& images,
                  ResourceTokens* tokens)
{
    if (!images.built()) {
        return false; // nothing to keep: a resize presupposes a built target
    }
    // The SHAPE is unchanged (the caller only takes this path when `planTarget` answered ResizeInPlace), so every
    // pipeline compiled for it stays; only what the extent decides is replaced.
    destroyAttachments(table, device, allocator, images);
    if (!createAttachments(table, device, allocator, images, tokens)) {
        destroyTarget(table, device, allocator, images);
        return false;
    }
    images.fresh.store(true, std::memory_order_relaxed);
    return true;
}

void destroyTarget(const VolkDeviceTable& table, const VkDevice device, MemoryAllocator& allocator, TargetObjects& images) noexcept
{
    destroyAttachments(table, device, allocator, images);
    images.depth.clear();
    images.fresh.store(true, std::memory_order_relaxed);
    images.desc = TargetDesc{};
}

VN_BACKEND_VK_NS_END

#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/DynamicRendering.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/backend_vk/internal/ResourceTokens.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/backend_vk/internal/TargetPlan.hpp>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief THE COLOUR ATTACHMENTS OF ONE TARGET: picture and sample columns that always have one size.
 *
 * @details
 * - ONE SIZE INVARIANT (`G1` / `G4`): the five columns of each role (image, memory slice, view, view token, layout)
 *   are only resized together, so a caller can never observe a picture list longer than its views or layouts.
 * - ZERO-COPY ACCESS: every accessor is a span over the owned vectors, which is what `DynamicRendering::PassRole` and
 *   the full-screen source binding consume without copying.
 * - SAMPLES ARE NON-EMPTY ONLY ON A MULTISAMPLED TARGET: the sample buffers are the images a multisampled pass draws
 *   into; the pictures are resolve targets (or the direct draw targets on a single-sampled target).
 */
struct ColorAttachments {
  private:
    struct Column {
        std::vector<VkImage>       images{};
        std::vector<MemorySlice>   memory{};
        std::vector<VkImageView>   views{};
        std::vector<ResourceToken> tokens{};
        std::vector<ImageLayout>   layouts{};

        void resize(const std::size_t count)
        {
            images.resize(count);
            memory.resize(count);
            views.resize(count);
            tokens.assign(count, ResourceToken{});
            layouts.assign(count, ImageLayout::Undefined);
        }

        void clear() noexcept
        {
            images.clear();
            memory.clear();
            views.clear();
            tokens.clear();
            layouts.clear();
        }
    };

  public:
    /** @brief Gets how many colour pictures the target has. */
    std::size_t pictureCount() const noexcept
    {
        return pictures_.images.size();
    }

    /** @brief Gets how many colour sample buffers the target has (0 on a single-sampled target). */
    std::size_t sampleCount() const noexcept
    {
        return samples_.images.size();
    }

    /** @brief Resizes every picture column together and initialises its layouts to `Undefined`. */
    void resizePictures(const std::size_t count)
    {
        pictures_.resize(count);
    }

    /** @brief Resizes every sample-buffer column together and initialises its layouts to `Undefined`. */
    void resizeSamples(const std::size_t count)
    {
        samples_.resize(count);
    }

    /** @brief Drops every picture and sample entry while keeping growth capacity. */
    void clear() noexcept
    {
        pictures_.clear();
        samples_.clear();
    }

    std::span<VkImage> pictureImages() noexcept { return pictures_.images; }
    std::span<const VkImage> pictureImages() const noexcept { return pictures_.images; }
    std::span<MemorySlice> pictureMemory() noexcept { return pictures_.memory; }
    std::span<const MemorySlice> pictureMemory() const noexcept { return pictures_.memory; }
    std::span<VkImageView> pictureViews() noexcept { return pictures_.views; }
    std::span<const VkImageView> pictureViews() const noexcept { return pictures_.views; }
    std::span<ResourceToken> pictureTokens() noexcept { return pictures_.tokens; }
    std::span<const ResourceToken> pictureTokens() const noexcept { return pictures_.tokens; }
    std::span<ImageLayout> pictureLayouts() noexcept { return pictures_.layouts; }
    std::span<const ImageLayout> pictureLayouts() const noexcept { return pictures_.layouts; }

    std::span<VkImage> sampleImages() noexcept { return samples_.images; }
    std::span<const VkImage> sampleImages() const noexcept { return samples_.images; }
    std::span<MemorySlice> sampleMemory() noexcept { return samples_.memory; }
    std::span<const MemorySlice> sampleMemory() const noexcept { return samples_.memory; }
    std::span<VkImageView> sampleViews() noexcept { return samples_.views; }
    std::span<const VkImageView> sampleViews() const noexcept { return samples_.views; }
    std::span<ResourceToken> sampleTokens() noexcept { return samples_.tokens; }
    std::span<const ResourceToken> sampleTokens() const noexcept { return samples_.tokens; }
    std::span<ImageLayout> sampleLayouts() noexcept { return samples_.layouts; }
    std::span<const ImageLayout> sampleLayouts() const noexcept { return samples_.layouts; }

  private:
    Column pictures_{};
    Column samples_{};
};

struct TargetObjects;

/**
 * @brief ONE TARGET'S DEPTH ATTACHMENT: absent, owned, or borrowed from another live target record.
 *
 * @details
 * - NEVER PARTIALLY NULL: an `Owned` state carries the attachment image, optional resolve picture and their layouts
 *   together; a `Borrowed` state carries the lender's weak edge and the lender picture token it was last checked
 *   against, and owns no handle of its own. Invalid combinations fail to compile rather than relying on a flag.
 * - THE BORROWED EDGE NAMES A TOKEN, NOT A COPIED VIEW: `ensure` revalidates the borrower every call against the
 *   lender's current picture token, so a lender that rebuilt its picture while keeping one forces a rebuild even if
 *   the driver recycled the old view handle.
 */
struct DepthAttachment {
    struct Owned {
        VkImage       image{ VK_NULL_HANDLE };
        MemorySlice   memory{};
        VkImageView   view{ VK_NULL_HANDLE };
        ResourceToken view_token{};
        ImageLayout   layout{ ImageLayout::Undefined };

        VkImage       resolve{ VK_NULL_HANDLE };
        MemorySlice   resolve_memory{};
        VkImageView   resolve_view{ VK_NULL_HANDLE };
        ResourceToken resolve_view_token{};
        ImageLayout   resolve_layout{ ImageLayout::Undefined };
    };

    struct Borrowed {
        std::weak_ptr<TargetObjects> lender{};
        ResourceToken                picture_token{};
    };

    /** @brief Answers whether this attachment is owned by the target. */
    bool isOwned() const noexcept
    {
        return std::holds_alternative<Owned>(state_);
    }

    /** @brief Answers whether this attachment borrows another target's picture. */
    bool isBorrowed() const noexcept
    {
        return std::holds_alternative<Borrowed>(state_);
    }

    /** @brief Gets the owned state, or null when absent/borrowed. */
    Owned* owned() noexcept
    {
        return std::get_if<Owned>(&state_);
    }

    /** @brief Gets the owned state, or null when absent/borrowed. */
    const Owned* owned() const noexcept
    {
        return std::get_if<Owned>(&state_);
    }

    /** @brief Gets the borrowed state, or null when absent/owned. */
    Borrowed* borrowed() noexcept
    {
        return std::get_if<Borrowed>(&state_);
    }

    /** @brief Gets the borrowed state, or null when absent/owned. */
    const Borrowed* borrowed() const noexcept
    {
        return std::get_if<Borrowed>(&state_);
    }

    /** @brief Installs an owned state (all handles and layouts together). */
    void setOwned(const Owned& owned_state) noexcept
    {
        state_ = owned_state;
    }

    /** @brief Installs a borrowed state naming @p lender and its last-seen @p token. */
    void setBorrowed(std::weak_ptr<TargetObjects> lender, const ResourceToken token) noexcept
    {
        state_ = Borrowed{ std::move(lender), token };
    }

    /** @brief Drops the state back to absent. */
    void clear() noexcept
    {
        state_ = std::monostate{};
    }

  private:
    std::variant<std::monostate, Owned, Borrowed> state_{};
};

/**
 * @brief One off-screen target's Vulkan objects: the images a pass draws into and the layouts they are in.
 *
 * @details
 * - WHAT IT OWNS AND WHAT IT DOES NOT. It owns the images, their memory and their views. It does NOT own the
 *   `RenderTarget` it was built for (the host owns that) and it does not decide WHEN to rebuild: the device asks
 *   `planTarget` and calls @ref buildTarget / @ref resizeTarget accordingly.
 * - NO RENDER PASS, NO FRAMEBUFFER. Dynamic rendering (Vulkan 1.3) states the attachments on the command buffer, so
 *   the set is exactly its images plus the layout each one holds (see @ref beginPass, and `DynamicRendering`). A load
 *   op is no longer a structure variant at all: it is one field of the pass' `VkRenderingAttachmentInfo`, which is
 *   what lets a HUD pass keep the picture and clear its own depth without a fourth load-op variant.
 * - SHAPE VS EXTENT. The ATTACHMENT SET (colour formats, depth format, sample count) decides what a pipeline is
 *   compatible with; the EXTENT decides only the images. That split is what lets a resize keep every pipeline
 *   compiled for the shape alive (`TargetAction::ResizeInPlace`, see `planTarget`).
 * - MRT. Every colour attachment is built, cleared and read back on its own; the rendering info references them in
 *   order, which is the order a fragment's output locations write.
 * - MULTISAMPLING IS A SHAPE FACT, AND IT ADDS A SECOND IMAGE PER ATTACHMENT. A target whose shape says `samples > 1`
 *   is drawn into MULTISAMPLED colour images and RESOLVES them into single-sample ones when the rendering instance
 *   ends. `colors` / `color_views` are then the RESOLVE images - the picture this device hands out, which is what a
 *   full-screen draw samples and what `readColorImage` copies - while `multisample_colors` /
 *   `multisample_color_views` are the sample buffers, which nothing samples and nothing reads back. The DEPTH is
 *   resolved the same way into `depth_resolve` / `depth_resolve_view` (`sample0`, so multisampling cannot change the
 *   depth a later pass tests against) ONLY WHEN THE DEPTH IS DECLARED READABLE (`TargetDesc::sampled_depth`): a
 *   sample buffer nobody declared readable keeps no second image and no resolve at all. `depthPicture()` /
 *   `depthPictureView()` name whichever depth image is the PICTURE - the resolve one on a multisampled target, the
 *   attachment itself otherwise, and NOTHING when the depth is multisampled and unread - and that is what a shader
 *   samples and what a borrower attaches.
 * - DEPTH-ONLY IS A SHAPE. A target with a depth attachment and no colour attachment is the engine's SHADOW MAP and
 *   builds like any other (the rendering info references no colour attachment, and a fragment's outputs are
 *   discarded); a target with neither attachment is not a target.
 * - MEMORY IS A SLICE OF THE DEVICE'S POOL. Each image asks the device's MemoryAllocator for a range (see MemorySlice)
 *   and binds it at that offset, so a scene with hundreds of targets reaches the driver a handful of times instead of
 *   once per image: `maxMemoryAllocationCount` is a per-device limit (the spec's floor is 4096) and the failure it
 *   produces reads like "out of memory" while the device may be nearly empty. This record owns the SLICES, not the
 *   memory - `destroyTarget` gives them back to the pool.
 * - WHO MAY TOUCH IT, AND UNDER WHAT . `buildTarget` / `resizeTarget` / `destroyTarget` all run inside
 *   `TargetTable::ensure` (or the session-end drain) with the table's map lock held, so the SHAPE, the images and the
 *   views are written under that one lock - and a reader that wants them takes the same lock (`TargetTable::peek`)
 *   instead of borrowing this record for a field read: the record outlives its map entry (`release` parks it, the park
 *   destroys it), so a borrow has no synchronisation to point at.
 * - THE LAYOUT RECORDS ARE THE FRAME BODY'S, AND THERE IS ONE PER IMAGE. `ColorAttachments`'
 *   picture/sample layouts and `DepthAttachment`'s layout records say where each image IS; the command
 *   that moves an image is the one that writes its record, through ONE of the two named verbs (`BarrierPlan::transitionImage`
 *   for a colour picture, @ref transitionDepthPicture for the depth picture) or as a whole set by @ref beginPass. The two
 *   readback verbs are deliberately NOT movers: each puts the image back in the layout it found, so a device verb that
 *   reads one image leaves every record as it was. Nothing here derives a layout from a flag, so the two answers an image
 *   could acquire - "the
 *   attachment is never sampled" and "the picture was sampled" - cannot disagree: on a single-sampled target the
 *   attachment IS the picture and therefore has ONE record. The FRAME GATE serialises them, not the map lock: one frame
 *   records at a time, and the claim hand-off (writer to next claimer) plus the gate (writer to a host verb; the
 *   readback verbs hold it exclusively) are what make their values current. @ref fresh is the one field a reader outside
 *   the gate touches (a readback's hint, the planner's), which is why it is atomic and why it is a SET-level fact ("no
 *   pass has drawn here") rather than an image layout. @ref resetLayouts is the (rare) exception that is not a mover:
 *   a frame whose commands never reached the queue put every image back to `Undefined`, which is the only true
 *   statement about content the GPU never wrote.
 * - IT IS A VALUE-LIKE RECORD with explicit build/destroy calls, because Vulkan has no destructors: `destroyTarget()`
 *   is idempotent so an error path may call it unconditionally.
 */
struct TargetObjects {
    /// The extent and the shape (engine formats + device formats) these objects were built for.
    TargetDesc desc{};

    /// The colour picture/sample columns under one size invariant, with zero-copy span accessors.
    ColorAttachments colors{};

    /// The depth attachment, owned or borrowed as one value (see DepthAttachment).
    DepthAttachment depth{};

    /// True until a pass has drawn into this attachment set: fresh images are UNDEFINED, so a pass that asked to LOAD
    /// an attachment is given CLEAR instead (loading an image nobody wrote is meaningless and invalid). It is the MIRROR of
    /// the layouts' own invariant (`no record differs from Undefined`) and exists for one reason: it is the only form of
    /// that fact a reader OUTSIDE the frame gate may take (a readback's NotReady hint, the planner's), which is also why
    /// it is atomic and why it is a SET-level answer rather than an image one. It is written where the layouts are.
    /// ATOMIC because the frame body is its only writer and takes no lock (see the class note); relaxed is enough -
    /// every decision a reader outside the gate takes from it is a hint that the gate re-checks.
    std::atomic<bool> fresh{ true };

    /** @brief Gets the target width in pixels. */
    int width() const noexcept
    {
        return desc.width;
    }

    /** @brief Gets the target height in pixels. */
    int height() const noexcept
    {
        return desc.height;
    }

    /** @brief Gets how many samples each pixel of this target is drawn with (always at least 1). */
    std::uint32_t samples() const noexcept
    {
        return desc.shape.samples > 1U ? desc.shape.samples : 1U;
    }

    /** @brief Answers whether the attachments are multisampled, i.e. whether `colors` are RESOLVE images. */
    bool isMultisampled() const noexcept
    {
        return samples() > 1U;
    }

    /** @brief Gets how many colour attachments the target has. */
    std::size_t colorCount() const noexcept
    {
        return desc.shape.device_color_formats.size();
    }

    /** @brief Gets one colour attachment's Vulkan format (`VK_FORMAT_UNDEFINED` for an index out of range). */
    VkFormat colorFormat(std::size_t index) const noexcept
    {
        return index < desc.shape.device_color_formats.size()
                   ? static_cast<VkFormat>(desc.shape.device_color_formats[index].code)
                   : VK_FORMAT_UNDEFINED;
    }

    /** @brief Answers whether the target owns a depth attachment. */
    bool hasDepth() const noexcept
    {
        return desc.shape.device_depth_format.code != DeviceFormat::kUndefined;
    }

    /** @brief Gets the depth attachment's Vulkan format (`VK_FORMAT_UNDEFINED` when there is none). */
    VkFormat depthFormat() const noexcept
    {
        return static_cast<VkFormat>(desc.shape.device_depth_format.code);
    }

    /**
     * @brief Answers whether this target RESOLVES its depth: multisampled, depth-attached, and declared readable.
     *
     * @details
     * - The declaration (`TargetDesc::sampled_depth`) is the third term on purpose: a picture nobody reads keeps its
     *   sample buffer, asks for no depth-resolve feature and resolves nothing when a pass ends, so the capability a
     *   target needs is the one it actually uses.
     *
     * @return true when the record owns a single-sample depth picture (see @ref hasDepthResolve).
     */
    bool resolvesDepth() const noexcept
    {
        return isMultisampled() && hasDepth() && desc.sampled_depth;
    }

    /** @brief Answers whether this target owns a resolved (single-sample) copy of its multisampled depth. */
    bool hasDepthResolve() const noexcept
    {
        const DepthAttachment::Owned* owned = depth.owned();
        return owned != nullptr && owned->resolve_view != VK_NULL_HANDLE;
    }

    /**
     * @brief Answers whether a READER may name this target's depth: a single-sample image exists (see @ref depthPicture).
     *
     * @return true for a single-sampled depth, and for a multisampled one whose declaration asked for a picture.
     */
    bool hasDepthPicture() const noexcept
    {
        return hasDepth() && (!isMultisampled() || hasDepthResolve());
    }

    /** @brief Answers whether this target's depth attachment is ANOTHER target's image (see RenderTarget::shareDepth). */
    bool borrowsDepth() const noexcept
    {
        return depth.isBorrowed();
    }

    /** @brief Gets the lender record a borrowed depth names, or empty when this target owns its depth. */
    std::shared_ptr<TargetObjects> depthLender() const noexcept
    {
        const DepthAttachment::Borrowed* borrowed = depth.borrowed();
        return borrowed != nullptr ? borrowed->lender.lock() : std::shared_ptr<TargetObjects>{};
    }

    /** @brief Answers whether this target borrows @p lender (pointer identity of the lender record). */
    bool borrowsFrom(const TargetObjects* lender) const noexcept
    {
        if (!borrowsDepth()) {
            return false;
        }
        const std::shared_ptr<TargetObjects> held = depthLender();
        return held.get() == lender;
    }

    /** @brief Gets the lender picture token this borrowed edge was last validated against. */
    ResourceToken borrowedDepthToken() const noexcept
    {
        const DepthAttachment::Borrowed* borrowed = depth.borrowed();
        return borrowed != nullptr ? borrowed->picture_token : ResourceToken{};
    }

    /** @brief Installs a borrowed depth edge naming @p lender and its picture @p token. */
    void borrowDepthFrom(std::weak_ptr<TargetObjects> lender, const ResourceToken token) noexcept
    {
        depth.setBorrowed(std::move(lender), token);
    }

    /** @brief Gets the DEPTH VIEW a pass ATTACHES: the owned one, or the lender's picture when this target borrows. */
    VkImageView depthAttachmentView() const noexcept
    {
        if (!borrowsDepth()) {
            const DepthAttachment::Owned* owned = depth.owned();
            return owned != nullptr ? owned->view : VK_NULL_HANDLE;
        }
        const std::shared_ptr<TargetObjects> lender = depthLender();
        return lender != nullptr ? lender->depthPictureView() : VK_NULL_HANDLE;
    }

    /** @brief Gets the DEPTH IMAGE a pass ATTACHES: the owned one, or the lender's picture when this target borrows. */
    VkImage depthAttachmentImage() const noexcept
    {
        if (!borrowsDepth()) {
            const DepthAttachment::Owned* owned = depth.owned();
            return owned != nullptr ? owned->image : VK_NULL_HANDLE;
        }
        const std::shared_ptr<TargetObjects> lender = depthLender();
        return lender != nullptr ? lender->depthPicture() : VK_NULL_HANDLE;
    }

    /**
     * @brief Gets the LENDER's own picture record: the image a borrowing target attaches IS that picture.
     *
     * @return The lender's layout for its picture, or `Undefined` when no lender is named.
     */
    ImageLayout lenderDepthLayout() const noexcept
    {
        const std::shared_ptr<TargetObjects> lender = depthLender();
        return lender != nullptr ? lender->depthPictureLayout() : ImageLayout::Undefined;
    }

    /**
     * @brief Gets the layout the depth ATTACHMENT image is in (a borrowing target answers with the LENDER's record).
     *
     * @note
     * - THE BORROW INDIRECTION LIVES IN THESE ACCESSORS, NOT AT THEIR CALL SITES: a borrower owns no depth image, so
     *   every question about one is a question about the lender's picture, and every answer is the lender's record.
     * - It is a STRUCTURAL statement rather than a measured one: lending revokes sampling for the frame (see
     *   RenderTarget::shareDepth), so the lender's picture is in the depth attachment layout whenever a borrower sees
     *   it - the point is that nothing here has to assume that.
     */
    ImageLayout depthAttachmentLayout() const noexcept
    {
        if (borrowsDepth()) {
            return lenderDepthLayout();
        }
        const DepthAttachment::Owned* owned = depth.owned();
        return owned != nullptr ? owned->layout : ImageLayout::Undefined;
    }

    /**
     * @brief Records that the depth ATTACHMENT image is now in @p layout (the lender's record when this target borrows).
     *
     * @param layout Where the pass left the attachment (see `ImageLayout`).
     */
    void setDepthAttachmentLayout(ImageLayout layout) noexcept
    {
        if (!borrowsDepth()) {
            if (DepthAttachment::Owned* owned = depth.owned(); owned != nullptr) {
                owned->layout = layout;
            }
            return;
        }
        if (const std::shared_ptr<TargetObjects> lender = depthLender(); lender != nullptr) {
            lender->setDepthPictureLayout(layout);
        }
    }

    /**
     * @brief Gets the layout the depth PICTURE is in (the resolve image's on a multisampled target, the attachment's
     *        otherwise; the LENDER's record when this target borrows).
     *
     * @note
     * - SELECTS A RECORD, it does not compute one: which image is the picture is a SHAPE fact (@ref hasDepthResolve),
     *   fixed for the record's lifetime, so there is never a second answer to keep in step.
     */
    ImageLayout depthPictureLayout() const noexcept
    {
        if (borrowsDepth()) {
            return lenderDepthLayout();
        }
        const DepthAttachment::Owned* owned = depth.owned();
        if (owned == nullptr) {
            return ImageLayout::Undefined;
        }
        return hasDepthResolve() ? owned->resolve_layout : owned->layout;
    }

    /**
     * @brief Records that the depth PICTURE is now in @p layout (the resolve image's record, the attachment's, or the
     *        LENDER's when this target borrows).
     *
     * @param layout Where the reader left the picture (see `ImageLayout`).
     */
    void setDepthPictureLayout(ImageLayout layout) noexcept
    {
        if (borrowsDepth()) {
            if (const std::shared_ptr<TargetObjects> lender = depthLender(); lender != nullptr) {
                lender->setDepthPictureLayout(layout);
            }
            return;
        }
        DepthAttachment::Owned* owned = depth.owned();
        if (owned == nullptr) {
            return;
        }
        if (hasDepthResolve()) {
            owned->resolve_layout = layout;
        }
        else {
            owned->layout = layout;
        }
    }

    /**
     * @brief Gets the depth image a READER sees: the resolve image on a multisampled target, the attachment else.
     *
     * @note
     * - A BORROWING TARGET OWNS NO PICTURE and answers `VK_NULL_HANDLE`: the image belongs to the lender, which is
     *   also the target a readback reads (see RenderBackend::readDepthImage) and the one a shader samples.
     * - A MULTISAMPLED DEPTH NOBODY DECLARED READABLE ANSWERS `VK_NULL_HANDLE` TOO: its sample buffer is not an image a
     *   sampler or a copy may name (see @ref hasDepthPicture), and answering with it would be the one way a caller
     *   could bind it anyway.
     */
    VkImage depthPicture() const noexcept
    {
        if (borrowsDepth() || !hasDepthPicture()) {
            return VK_NULL_HANDLE;
        }
        const DepthAttachment::Owned* owned = depth.owned();
        if (owned == nullptr) {
            return VK_NULL_HANDLE;
        }
        return hasDepthResolve() ? owned->resolve : owned->image;
    }
    /** @brief Gets one colour picture's generation token, or zero when out of range. */
    ResourceToken colorViewToken(const std::size_t index) const noexcept
    {
        const std::span<const ResourceToken> tokens = colors.pictureTokens();
        return index < tokens.size() ? tokens[index] : ResourceToken{};
    }

    /** @brief Gets the generation token of the depth picture a reader sees (zero for a borrowed or unreadable depth). */
    ResourceToken depthPictureViewToken() const noexcept
    {
        if (borrowsDepth() || !hasDepthPicture()) {
            return {};
        }
        const DepthAttachment::Owned* owned = depth.owned();
        if (owned == nullptr) {
            return {};
        }
        return hasDepthResolve() ? owned->resolve_view_token : owned->view_token;
    }

    /** @brief Gets the generation token of the depth view a pass attaches (the lender's picture token when borrowed). */
    ResourceToken depthAttachmentViewToken() const noexcept
    {
        if (!borrowsDepth()) {
            const DepthAttachment::Owned* owned = depth.owned();
            return owned != nullptr ? owned->view_token : ResourceToken{};
        }
        const std::shared_ptr<TargetObjects> lender = depthLender();
        return lender != nullptr ? lender->depthPictureViewToken() : ResourceToken{};
    }

    /** @brief Gets the view of @ref depthPicture (what a shader samples and what a LENDER hands to a borrower). */
    VkImageView depthPictureView() const noexcept
    {
        if (borrowsDepth() || !hasDepthPicture()) {
            return VK_NULL_HANDLE;
        }
        const DepthAttachment::Owned* owned = depth.owned();
        if (owned == nullptr) {
            return VK_NULL_HANDLE;
        }
        return hasDepthResolve() ? owned->resolve_view : owned->view;
    }

    /**
     * @brief MOVES the depth PICTURE to @p to, recording the barrier from the record that belongs to it.
     *
     * @details
     * - THE MOVER FOR THE ONE IMAGE WHOSE RECORD IS INDIRECTED (a borrower's is the lender's, a multisampled target's is
     *   the resolve image's). Asking the record first - `depthPictureLayout()` - and then writing it is why this is a verb
     *   on the record rather than `BarrierPlan::transitionImage`, which needs a record the caller can address.
     * - IT ANSWERS WHETHER ANYTHING MOVED: a picture already in @p to records no barrier, which is the skip an earlier
     *   pass of the same frame has already earned.
     *
     * @param table    The device's entry points (volk table).
     * @param commands The command buffer being recorded.
     * @param to       The usage the picture is about to be in.
     * @param tally    Receives the barrier this move recorded (see `BarrierTally`), or null.
     * @return true when a barrier was recorded.
     */
    bool transitionDepthPicture(const VolkDeviceTable& table, VkCommandBuffer commands, ImageLayout to, BarrierTally* tally = nullptr) noexcept;

    /**
     * @brief Puts this set's own layout records back to `Undefined` because the commands that would have moved them
     *        never ran.
     *
     * @details
     * - WHY THIS IS NOT "IMPORTANTLY WRONG": the records follow the RECORDED commands on the premise that the command
     *   buffer reaches the queue (`C1`: one submission per frame, one fence wait). A frame that failed before its
     *   submission - no command buffer, a submit the driver refused - wrote commands the GPU never executed, so every
     *   image is still where the LAST EXECUTED frame left it and its contents are the pass' own business. `Undefined`
     *   is the only honest answer then, and it is also the SAFE one: the next pass discards what is there instead of
     *   loading it, and a barrier stated from `Undefined` is legal whatever the image really holds.
     * - A BORROWED DEPTH IS THE LENDER'S RECORD, so it is not this set's to reset: the frame body logs the lender's
     *   previous layout before a borrowing pass opens and restores it in reverse on rewind (`FrameDriver`), because
     *   clearing it here would discard a picture the lender wrote or lose the exact record a failed frame must keep.
     * - `fresh` follows: no pass has drawn into this set as far as anything on the GPU is concerned, so a readback's
     *   `NotReady` hint and a first pass' CLEAR are the right answers again (`G4`).
     * - NOT a mover: this is a bookkeeping rewind for a frame that did not run, and the only caller is the frame body's
     *   failure path (see `FrameDriver::executeFrame`).
     */
    void resetLayouts() noexcept;

    /**
     * @brief Records this set's attachment transitions and opens the rendering instance a pass draws into.
     *
     * @details
     * - THE 1.3 REPLACEMENT for the render pass variant this record used to own: the attachments and their load ops are
     *   stated on the command buffer (see `DynamicRendering::beginRendering`), and the layouts it transitions FROM are
     *   the per-image records above - TRANSCRIBED, not derived. This call decides WHICH record belongs to which role
     *   (`isMultisampled()` picks the sample buffers or the pictures; `hasDepthResolve()` picks the resolve image or the
     *   attachment), and every mover in the backend writes the record of the image it moved.
     * - THE RESOLVE IS THE FRAME'S, NOT THE TARGET'S (`G1`): a multisampled set's sample buffers are resolved ONCE per
     *   frame, by the pass `last_writer` names - the one nothing later writes this target through. Every earlier pass
     *   stores them and the next one loads them, so a resolve (and the `DontCare` store it earns) on an earlier pass
     *   would blend the next pass onto content nobody wrote (see `resolvesSampleBuffers`).
     * - IT UPDATES THAT BOOKKEEPING: after the call every image rendering writes - and the resolve targets it writes
     *   through - is in the attachment layout, which is what a later pass, a sampling transition or a readback names as
     *   its starting point. The record follows the recorded COMMANDS, not the GPU's progress: everything below is
     *   recorded after this pass, so from here on the images ARE in the rendering layout. The pass is expected to end
     *   with @ref endPass. (The premise is that the command buffer reaches the queue; a frame that never did rewinds
     *   them with @ref resetLayouts.)
     * - TWO DEPTH IMAGES, TWO RECORDS - OR ONE. A multisampled target's depth attachment and the picture it resolves
     *   into are different images, so each has its own record; a single-sampled target's attachment IS its picture, so
     *   it has ONE record and `depthPictureLayout()` names it - which is why a reader's sampling and the next pass'
     *   transition cannot state different layouts for the same image.
     * - A BORROWED DEPTH IS THE LENDER'S RECORD: the accessors above answer with the lender's layout and write the new one
     *   back to it, so this function has no borrowing branch - it states "the pass left this set's depth in the attachment
     *   layout" and the record that fact belongs to is the one that receives it. The pass LOADs AND STOREs that depth (a
     *   pass may neither clear nor discard an image another pass wrote - see RenderTarget::shareDepth).
     * - A SET WITH NO DEPTH WRITES NO DEPTH RECORD: a colour-only target leaves `depth_layout` and
     *   `depth_picture_layout` `Undefined`, which is the truth about an image it does not have.
     *
     * @param table       The device's entry points (volk table).
     * @param commands    The command buffer being recorded (outside any rendering instance).
     * @param ops         The pass' per-attachment load/store ops and clear values (see PassAttachmentOps).
     * @param last_writer Whether no later pass of this frame writes this target (see `resolvesSampleBuffers`).
     * @param tally       Receives what the pass' entry dependency cost (see `BarrierTally`), or null.
     */
    void beginPass(const VolkDeviceTable& table, VkCommandBuffer commands, const PassAttachmentOps& ops, bool last_writer, BarrierTally* tally = nullptr);

    /**
     * @brief Closes the rendering instance @ref beginPass opened (see `DynamicRendering::endRendering`).
     *
     * @param table    The device's entry points (volk table).
     * @param commands The command buffer the pass was recorded into.
     */
    void endPass(const VolkDeviceTable& table, VkCommandBuffer commands) const noexcept;

    /** @brief Gets the pipeline compatibility of this target (the value its description states), borrowed from this record. */
    const RenderPassCompatibility& compatibility() const noexcept
    {
        return desc.shape;
    }

    /** @brief Answers whether every object a pass needs exists for @ref desc. */
    bool built() const noexcept;

    /** @brief Answers whether these objects were built for exactly @p wanted (extent and shape). */
    bool matches(const TargetDesc& wanted) const noexcept
    {
        return desc == wanted;
    }
};

/**
 * @brief EVERY colour format the SDK's vocabulary defines, in declaration order.
 *
 * @details
 * - THE LIST IS DERIVED FROM THE ENUM, NOT COPIED: `RenderTarget::ColorFormat`'s values are the
 *   contiguous integers `0..RG32F`, so the array is built from that range instead of a second hand-written list. A
 *   value inserted anywhere before `RG32F` is therefore covered without editing this file, and `buildableColorFormats`
 *   cannot answer "this device does not back it" for a format it never asked about.
 * - THE ONE EDIT THIS FILE STILL OWNS: a value appended AFTER `RG32F` moves the end of the range. The mapping switches
 *   in this backend do not compile until the new value is handled (`vn_compile_options` makes an unhandled enumerator
 *   an error), and that is the moment to extend the bound here.
 */
inline constexpr auto kColorFormats = [] {
    constexpr std::size_t kCount = static_cast<std::size_t>(vn::graphics::RenderTarget::ColorFormat::RG32F) + 1U;
    std::array<vn::graphics::RenderTarget::ColorFormat, kCount> formats{};
    for (std::size_t index = 0; index < kCount; ++index) {
        formats[index] = static_cast<vn::graphics::RenderTarget::ColorFormat>(index);
    }
    return formats;
}();

/**
 * @brief Gets the Vulkan format a target's colour attachment asks for.
 *
 * @details
 * - `RGBA8` maps to the linear `R8G8B8A8_UNORM` spelling: the SDK's enum is a PROJECTION (it covers the sRGB spelling
 *   too, see RenderTarget::ColorFormat), and an off-screen target that a shader samples and a probe reads is linear.
 * - A ONE- OR TWO-CHANNEL value maps to the Vulkan format of the same channel count and family (`R8` is
 *   `R8_UNORM`, `RG16F` is `R16G16_SFLOAT`): the vocabulary's `channels x family` rule IS the mapping, so a new value
 *   has exactly one spelling here and no choice to make.
 *
 * @param format The target's colour format.
 * @return The Vulkan format.
 */
VkFormat colorFormatOf(vn::graphics::RenderTarget::ColorFormat format) noexcept;

/** @brief Gets the format's spelling for a diagnostic message (never null, never empty).
 *
 * @param format The target's colour format.
 * @return `"RGBA8"` / `"R8"` / ... as the header spells them, or `"unknown"` for a value this build does not know.
 */
std::string_view colorFormatName(vn::graphics::RenderTarget::ColorFormat format) noexcept;

/**
 * @brief Gets the format features a COLOUR TARGET needs: the bits the image usages `buildTarget` asks for must be
 *        backed by.
 *
 * @details
 * - Three uses, three bits: the pass draws into the image (`COLOR_ATTACHMENT`), a later pass samples it (`SAMPLED`),
 *   and a readback copies it (`TRANSFER_SRC`). The mask mirrors `buildTarget`'s own usage flags, so "this device can
 *   build that target" and "the image asks for something the format does not back" cannot be answered differently.
 *
 * @return The OR of the feature bits a colour format must offer.
 */
std::uint32_t colorTargetFeatures() noexcept;

/** @brief Answers whether @p optimal_tiling_features (a `VkFormatProperties::optimalTilingFeatures` value) serves
 *         every use a colour target of this backend has.
 *
 * @param optimal_tiling_features The device's answer for one format.
 * @return true when every bit of `colorTargetFeatures()` is present.
 */
bool supportsColorTarget(std::uint32_t optimal_tiling_features) noexcept;

/**
 * @brief Asks the device which of the SDK's colour formats it can build as a target: bit N of the answer is
 *        `1u << static_cast<std::uint32_t>(format)` for every `kColorFormats[N]` the device serves.
 *
 * @details
 * - READ ONCE PER SESSION (see `TargetTable::Limits`): a format's support is a property of the physical device, and a
 *   build compares against the answer instead of asking the driver per frame.
 * - A format whose bits are missing is REFUSED at build time with a diagnostic naming it (`ensure`), not attempted and
 *   failed obscurely: `vkCreateImage`/pipeline creation would otherwise fail with a validation message no host can
 *   act on.
 *
 * @param physical The physical device (null answers 0: nothing is buildable without a device).
 * @return The bit set of buildable colour formats.
 */
std::uint32_t buildableColorFormats(VkPhysicalDevice physical) noexcept;

/**
 * @brief Gets the Vulkan format a target's depth attachment asks for (0/`UNDEFINED` for "no depth").
 *
 * @param format The target's depth format.
 * @return The Vulkan format.
 */
VkFormat depthFormatOf(vn::graphics::RenderTarget::DepthFormat format) noexcept;

/**
 * @brief Gets the aspect mask a barrier on a depth image of @p format must name.
 *
 * @details
 * - A COMBINED DEPTH+STENCIL FORMAT NEEDS BOTH ASPECTS in a barrier unless the device enables
 *   `separateDepthStencilLayouts`, even though nothing here ever writes stencil (VUID-VkImageMemoryBarrier-image-03320;
 *   the validation layer refuses a depth-only aspect on such an image). This backend's `D24` is Vulkan's
 *   `D24_UNORM_S8_UINT`, so the shadow map is exactly that case.
 * - A VIEW is not a barrier: it may name the depth aspect alone, which is what `createView` does.
 *
 * @param format The depth image's format.
 * @return `DEPTH|STENCIL` for a combined format, `DEPTH` otherwise.
 */
VkImageAspectFlags depthAspectMask(VkFormat format) noexcept;

/**
 * @brief Creates everything `images.desc` describes: the images and their views.
 *
 * @details
 * - `desc.width` / `height` and the shape must be set first; they are the description the objects are built for.
 * - A shape whose `samples` is above 1 builds the multisampled attachments AND their single-sample resolve images (see
 *   the class note): the rendering instance resolves the colour into `colors`, and states the resolve on each sample
 *   buffer's attachment info.
 * - On failure the function destroys whatever it made and answers false, so the caller never holds a half-built target
 *   (the same rule the device's `initialize` follows).
 *
 * @param table     The device's entry points (volk table).
 * @param device    The logical device.
 * @param allocator The device's memory pool (every attachment asks it for a slice).
 * @param images    The record to fill.
 * @return true when every object exists.
 */
[[nodiscard]] bool buildTarget(const VolkDeviceTable& table,
                               VkDevice device,
                               MemoryAllocator& allocator,
                               TargetObjects& images,
                               ResourceTokens* tokens = nullptr);

/**
 * @brief Rebuilds the images and views for a new EXTENT, keeping the shape.
 *
 * @details
 * - This is `TargetAction::ResizeInPlace`: the shape did not change, so every pipeline compiled for it stays valid;
 *   only what the extent decides is replaced.
 * - On failure the target is left with no attachments (and no stale objects), so the caller reports and retries later.
 *
 * @param table     The device's entry points (volk table).
 * @param device    The logical device.
 * @param allocator The device's memory pool.
 * @param images    The record whose `desc` already states the new extent and the unchanged shape.
 * @return true when the new attachments exist.
 */
[[nodiscard]] bool resizeTarget(const VolkDeviceTable& table,
                                VkDevice device,
                                MemoryAllocator& allocator,
                                TargetObjects& images,
                                ResourceTokens* tokens = nullptr);

/**
 * @brief Destroys every object `images` holds (idempotent), including the images and the description.
 *
 * @param table     The device's entry points (volk table).
 * @param device    The logical device.
 * @param allocator The device's memory pool (the slices are given back to it).
 * @param images    The record to clear.
 */
void destroyTarget(const VolkDeviceTable& table, VkDevice device, MemoryAllocator& allocator, TargetObjects& images) noexcept;

VN_BACKEND_VK_NS_END

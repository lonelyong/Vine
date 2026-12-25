#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/math/Matrix4x4.hpp>
#include <vine/Ptr.hpp>

#include "DepthView.hpp"
#include "Light.hpp"

VN_GRAPHICS_NS_BEGIN


using vn::math::Mat4d;

/**
 * @brief A render target's DESCRIPTION: the attachments, formats and size a backend materialises.
 *
 * @details
 * - An off-screen frame buffer as a VALUE: colour and depth formats, size and sample count. It owns no GPU image and
 *   no device handle (the same split Texture states for itself); a backend builds the images from this description.
 * - Readback belongs to the DEVICE (RenderDevice::readColorImage / readDepthImage), not to the target: a target
 *   says what the picture IS, it does not hold a copy of the pixels.
 * - THREAD [HOST SERIALIZED] (default): a target is created and configured by its content owner, while the frame's
 *   engine half reads its shape when it executes a frame that names it (`FrameDescription::Pass::draw::target` is
 *   borrowed). Its mutators (`attachColor` / `attachDepth` / `setSize` / `setSamples` / `setDepthPromotion` /
 *   `shareDepth` / `setProducerViewProjection` / `setShadowOf`) are content-thread acts that must land between
 *   frames - `PassChain::resize` waits for the frame interval before restating its named targets. A setter racing a
 *   recording frame is a data race, not a late update.
 */
class VN_GRAPHICS_API RenderTarget {

  public:
    /** @brief A colour attachment's pixel layout: one, two or four channels of one numeric family.
     *
     * @details
     * - THE VOCABULARY IS A CROSS PRODUCT, `channels x family`, stated once so that no value is an arbitrary
     *   exception: the channel counts are 1, 2 and 4 (a THREE-channel colour attachment is not a format any API
     *   family offers), and the families are 8-bit UNORM, 16-bit float and 32-bit float.
     * - WHAT EACH FAMILY IS FOR - the width is the product's own precision, not a preference:
     *   - 8-bit: a colour, a coverage mask, a weight in [0, 1]. One channel is one byte, so a texel is 1, 2 or 4
     *     bytes and the colour readback copies those bytes as they are stored (`colorBytesPerTexel`).
     *   - 16-bit float: an HDR quantity, a luminance, a depth-like slice - a value that needs RANGE. 32-bit float is
     *     the same with the precision a downsample or an accumulation needs. Both float families render and sample;
     *     reading one back answers `Unsupported`, because the byte-per-channel packing a colour readback promises does
     *     not describe a float texel (see Readback.hpp).
     * - A SHADER WRITES `vec4` WHATEVER THE CHANNEL COUNT IS: the attachment keeps the channels it declares and drops
     *   the rest, so an effect pass writing an SSAO mask into `R8` needs no second fragment-output contract.
     * - NOT A PIXEL-FORMAT MIRROR AND NOT AN UPLOAD FORMAT: no sRGB spelling (colour space is a projection, see
     *   `Colorf` / `Color`), no integer family (an integer attachment needs an integer fragment output - a different
     *   shader contract), no packed 10/11-bit colour. A target states what a pass PRODUCES.
     * - THE TRANSFER FUNCTION IS THE DEVICE FORMAT'S, and an offscreen 8-bit target is LINEAR: nothing encodes into it,
     *   so an 8-bit offscreen attachment is a DATA format (a mask, a weight, the bytes a test compares). The one encode
     *   is the store into a PRESENTING target, whose sRGB format applies it; a lit picture that a human will look at,
     *   and that must survive an offscreen hop, is `RGBA16F` until that write (see graphics-rendering.md 2.14 and
     *   ADR-2026-11-26-linear-light-is-encoded-by-the-target-format). A readback of an 8-bit target answers those
     *   stored linear bytes, not the picture the window shows.
     */
    enum class ColorFormat : std::uint8_t
    {
        RGBA8,   // 8-bit unsigned normalized RGBA. A PROJECTION: it covers the linear (`*_UNORM`) and the
                 // sRGB (`*_SRGB`) spelling of that depth, and which one a target really uses is the
                 // BACKEND's pick (see the note on the surface below).
        RGBA16F, // 16-bit float RGBA (linear; there is no sRGB spelling of a float format).
        RGBA32F, // 32-bit float RGBA (linear).
        R8,      // 8-bit UNORM, one channel: a coverage / SSAO mask, a weight, a greyscale product.
        RG8,     // 8-bit UNORM, two channels: a packed pair of 8-bit products (a low-precision normal.xy, two masks).
        R16F,    // 16-bit float, one channel: a luminance, an SSAO product, a depth-like slice that needs range.
        RG16F,   // 16-bit float, two channels: a velocity buffer, an octahedral normal.xy.
        R32F,    // 32-bit float, one channel: a full-precision depth slice (a Hi-Z level), an accumulation.
        RG32F,   // 32-bit float, two channels: a velocity buffer at full precision.
    };

    /**
     * @brief What a depth attachment stores: the precision, and which of the two number systems it uses.
     *
     * @details
     * - A PROJECTION, NOT A DEVICE-FORMAT MIRROR (as ColorFormat is): `D24` is the one value whose device format
     *   carries a second channel - the shipped backend pairs it with 8 stencil bits, so `readDepthImage` answers
     *   `Unsupported` for it (there is no plain depth copy), and `depthBytesPerTexel` answers nothing.
     * - `D32` MEANS "THE 32-BIT DEPTH THIS DEVICE HAS", AND THE SHIPPED BACKEND'S IS A FLOAT ONE: Vulkan has no
     *   unsigned 32-bit depth format, so `D32` renders as that backend's `D32F` format - the two are one device format
     *   there. The substitution is part of the contract, not an implementation detail (`G4`): `depthBytesPerTexel(D32)`
     *   is 4 and `decodeDepth` reads those four bytes as a FLOAT, which is what a host comparing depth values gets.
     *   A device with a normalized unsigned 32-bit depth would need its own spelling here; none the SDK drives has
     *   one.
     * - DEPTH IS COMPARED, NEVER COLOUR-MIXED: no transfer function, no resolve and no arithmetic treats a depth texel
     *   as a colour, so a substitution costs precision only.
     */
    enum class DepthFormat : std::uint8_t
    {
        D16,  // 16-bit unsigned normalized depth.
        D24,  // 24-bit unsigned normalized depth; the shipped backend pairs it with 8 stencil bits (no plain copy).
        D32,  // 32-bit depth: the device's own 32-bit format - a FLOAT one on the shipped backend (see the note above).
        D32F, // 32-bit float depth.
    };

  public:
    RenderTarget();

  public:
    /** @brief Returns the render target name.
     *
     * @details
     * - An optional identity label used for diagnostics and logs (a pipeline builder names the targets it creates,
     *   e.g. the Deferred G-buffer).
     *
     * @return The target name (empty when unset).
     */
    const String& name() const noexcept;

    /** @brief Sets the render target name.
     *
     * @param name The new name (empty clears it).
     */
    void setName(const String& name);

  public:
    /** @brief Appends a color attachment (attachment index = current count).
     *
     * @details
     * - A render target may carry several color attachments (MRT / G-buffer): each is an independent texture written
     *   by fragment output location @p i and later sampleable on its own (see colorFormat(int) / colorCount()).
     * - Single-attachment callers are unaffected: attaching once keeps the historical one-color behaviour.
     *
     * @param format Color buffer format.
     */
    void attachColor(ColorFormat format);

    /** @brief Attaches a depth buffer.
     *
     * @param format Depth buffer format.
     */
    void attachDepth(DepthFormat format);

    /** @brief Returns whether this target's depth may be promoted to a sampleable texture after the pass renders.
     *
     * @return True when the depth is sampleable (the default).
     */
    bool isDepthPromoted() const;

    /** @brief Sets whether the backend may end this target's depth in a sampleable (SHADER_READ_ONLY) layout.
     *
     * @details
     * - False keeps the depth as a plain depth attachment so ANOTHER target can borrow it for a later depth test in
     *   the same frame (see shareDepth); such a depth must not be sampled.
     * - ON A MULTISAMPLED TARGET IT ALSO DECIDES WHETHER A DEPTH PICTURE EXISTS AT ALL: a readable depth is resolved
     *   into a single-sample image (which is what a shader samples and a borrower attaches), and an unread one keeps
     *   only its sample buffer - so the target asks for no depth-resolve feature and resolves nothing when a pass
     *   ends. The built-in forward recipe declares its multisampled picture that way: a full-screen copy shows its
     *   colour, and nothing reads its depth.
     * - The deferred G-buffer usually needs its depth only for that later occlusion, so the pipeline builder turns
     *   promotion off when a composite shares it.
     *
     * @param promote True to keep the depth sampleable (the default).
     */
    void setDepthPromotion(bool promote);

    /** @brief Returns the target whose depth this target borrows.
     *
     * @return The depth source, or null when this target owns its depth.
     */
    rptr<RenderTarget> depthSource() const;

    /** @brief Returns the borrowed depth as the VALUE it is stored as (see DepthView).
     *
     * @details
     * - The value form of the edge: the same fact `depthSource()` answers as a raw pointer, with the target held
     *   alive. A host or a pass compares and passes this instead of naming a bare target.
     *
     * @return The view, invalid when this target owns its depth.
     */
    DepthView sharedDepth() const;

    /** @brief Makes this target reuse @p view's depth image instead of allocating its own.
     *
     * @details
     * - Lets two off-screen targets share one depth buffer within a frame: the source renders first (its depth is
     *   preserved via a depth-LOAD pass here) and this target draws against the same depth (a deferred-lit composite
     *   testing forward content against the G-buffer depth).
     * - Constraints: both targets are off-screen and equally sized, the source renders earlier in the frame, and the
     *   source's depth is not promoted to a sampled texture (see setDepthPromotion).
     * - THE EDGE IS A VALUE (see DepthView): it names an image, keeps the lender alive, and can be declared on the
     *   PASS that draws against it (PassDesc::depth_view) instead of on the target - a pass is what draws, so it
     *   is what states the edge; the target's field is the mechanism a backend builds its framebuffer from.
     * - An invalid view clears the sharing: this target goes back to owning its depth.
     *
     * @param view The depth image this target draws against.
     */
    void shareDepth(DepthView view);

    /** @brief Gets the render target width. */
    int width() const;

    /** @brief Gets the render target height. */
    int height() const;

    /** @brief Sets the render target dimensions.
     *
     * @note
     * - The size is maintained by the target's owner at the appropriate time (e.g. on a surface resize the code that
     *   created the target calls this with the size it wants).
     * - The device states how large a target may be: `Capabilities::limits.max_target_extent` is the largest width or
     *   height one target may declare, and a larger declaration is refused (reported once) rather than clamped.
     *
     * @param w Width in pixels.
     * @param h Height in pixels.
     */
    void setSize(int w, int h);

    /** @brief Gets how many samples each pixel of this target is drawn with (1 = no multisampling).
     *
     * @return The sample count (always at least 1).
     */
    std::uint32_t samples() const;

    /** @brief Sets how many samples each pixel of this target is drawn with.
     *
     * @details
     * - A property of the TARGET, not of a pass or a pipeline: the images are what carry samples, and every
     *   pass drawing into this target inherits them (a pipeline's identity includes the target's shape).
     *   One target, one sample count.
     * - WHAT IT COVERS, and what it does not:
     *   - Off-screen targets are drawn multi-sampled and RESOLVED when the pass ends, so the colour a later
     *     pass samples, and the pixels a readback answers, are the resolved picture - one colour per pixel,
     *     with geometry edges averaged instead of stepped.
     *   - A DEPTH a shader samples (see setDepthPromotion / shareDepth) has to be a single-sample picture: a
     *     multi-sampled target DECLARED readable owns that picture (the backend resolves the sample buffer into it),
     *     and a backend that cannot resolve depth refuses that target with a diagnostic naming it (it never draws at
     *     another count). A target that declares its depth UNREAD builds no such picture: the sample buffer stays a
     *     draw target, nothing is resolved, and no depth-resolve feature is asked for (this is the built-in forward
     *     recipe's multisampled picture - a full-screen copy shows its colour and never reads its depth).
     *     A MULTI-SAMPLED TARGET THAT BORROWS a depth is refused by every backend: one depth image cannot be a
     *     multi-sample attachment for one pass and a single-sample one for another.
     *   - The DEFAULT FRAMEBUFFER is the window's image set and its sample count belongs to the window: a
     *     target that draws into it is single-sample whatever this says. Antialiasing a window is the
     *     off-screen + present shape the built-in forward recipe states as one field
     *     (BuiltinPipelineDesc::samples): draw into a multi-sampled off-screen target, then present it with
     *     the full-screen pass.
     *
     * @note
     * - Read the device's limit before choosing a count: `Capabilities::limits.max_samples` is the largest count the
     *   backend can build, and the counts are powers of two. A count the device cannot build is refused (reported
     *   once) rather than silently lowered, so `samples()` is always the count the target was drawn with.
     * - 0 is not "automatic": a sample count below 1 means 1.
     *
     * @param samples Samples per pixel (1 = none).
     */
    void setSamples(std::uint32_t samples);

    /** @brief Returns whether a color attachment is configured. */
    bool hasColor() const;

    /** @brief Returns whether a depth attachment is configured.
     *
     * @note True for an own depth attachment or one borrowed via shareDepth(); readback of a borrowed depth goes
     *       through the source target (see RenderDevice::readDepthImage).
     */
    bool hasDepth() const;

    /** @brief Gets the number of configured color attachments.
     *
     * @return Color attachment count (0 when none).
     */
    int colorCount() const;

    /** @brief Gets the format of one color attachment (attachment 0 unless one is named).
     *
     * @details
     * - ABSENCE IS ABSENCE: an index that names no configured attachment answers nullopt, never a
     *   plausible-looking default format.
     *
     * @param index Color attachment index in [0, colorCount()).
     * @return The attachment's format, or nullopt when @p index names no configured attachment.
     */
    std::optional<ColorFormat> colorFormat(int index = 0) const noexcept;

    /** @brief Gets the configured depth attachment format.
     *
     * @details
     * - ABSENCE IS ABSENCE: a target that owns no depth attachment answers nullopt. A borrowed depth
     *   (see shareDepth) is the lender's image and the lender's format; ask the lender.
     *
     * @return The own depth format, or nullopt when this target owns no depth attachment.
     */
    std::optional<DepthFormat> depthFormat() const noexcept;

    /** @brief Returns whether this is a usable off-screen buffer.
     *
     * @details
     * - A target is valid when it has at least one attachment and positive dimensions; a valid (non-null) target
     *   passed to a backend means "render into this off-screen buffer" as opposed to the default framebuffer.
     * - A depth borrowed via shareDepth() is not an OWN attachment: a target that borrows depth still needs at least
     *   one attachment of its own (a colour attachment) to be valid — it has to render something.
     *
     * @return true when the target has an attachment and a positive size.
     */
    bool isValid() const;

    /** @brief States the view-projection this target's producer rendered with.
     *
     * @details
     * - A target is not only an image: when a pass renders it from a CAMERA whose space a later consumer must map its
     *   own fragments into, the matrix that does it belongs to the producer's statement, not to the consumer's guess.
     *   The shadow map is the working example — the shading samples it by projecting the fragment through
     *   `light_vp * inverse(view)` — and stating it here keeps the ONE derivation (the pipeline that built the light
     *   camera) as the only one, whether the consumer is a fullscreen pass or a content slot that has to fill a block
     *   (see ShaderAbi.hpp VineShadowBlock).
     * - LEFT UNSET when nobody states one, which is what "this target is not a projected image" means: the answer is
     *   `nullopt`, never a plausible-looking identity matrix. The identity is a real projection a producer may state.
     *
     * @param view_projection The producer's projection * view matrix.
     */
    void setProducerViewProjection(const vn::math::Mat4d& view_projection);

    /** @brief Gets the view-projection this target's producer rendered with, when one was stated.
     *
     * @details
     * - ABSENCE IS NOT IDENTITY: a target nobody projected answers `nullopt`; a shadow map (or any camera-rendered
     *   target whose producer stated one) answers the matrix. A consumer looking for a shadow map asks this, not the
     *   order a pass declares its inputs in.
     *
     * @return The producer's projection * view matrix, or nullopt when none was stated.
     */
    const std::optional<Mat4d>& producerViewProjection() const noexcept;

    /** @brief States that this target IS the shadow map of @p light; gets whose map it is.
     *
     * @details
     * - A fact about the MAP, which is where the pairing belongs. The pass that reads it stays a generic consumer -
     *   it declares targets as its inputs and nothing else - and no consumer has to infer from declaration order
     *   which of its inputs is a shadow map, because a G-buffer has a depth too.
     * - A target is a light's shadow map for as long as that light says it casts (Light::isCastingShadow, the runtime
     *   switch, next to the ShadowSettings a consumer reads the bias from).
     * - The target HOLDS the light: a map is useless without the light it belongs to, and both the map and its
     *   consumer can outlive the scene that built them (a retained backend target outliving a phase is exactly how a
     *   borrowed pointer here became a dangling one).
     *
     * @param light Light this target is the shadow of (null: this target is not a shadow map).
     */
    void setShadowOf(sptr<const Light> light);

    /** @brief Gets the light this target is a shadow map of.
     *
     * @return The light, or null when this target is not a shadow map.
     */
    rptr<const Light> shadowOf() const;

  private:
    // Optional identity label for diagnostics and logs (see setName()).
    String name_;
    // One entry per configured color attachment, in attachment order.
    std::vector<ColorFormat>   color_formats_;
    std::optional<DepthFormat> depth_format_;
    bool                       depth_promotion_ = true; // depth ends sampleable (SHADER_READ_ONLY)
    DepthView                depth_view_;             // the depth image this target draws against (invalid = own)
    // The view-projection the producer rendered this target with (see setProducerViewProjection), or nullopt when
    // nobody stated one - absence is not the identity matrix (see producerViewProjection).
    std::optional<Mat4d>       producer_view_projection_;
    sptr<const Light> shadow_of_; // whose shadow map this is, when it is one (held: see setShadowOf)
    int                        width_   = 1;
    int                        height_  = 1;
    std::uint32_t              samples_ = 1; // samples per pixel (see setSamples; 1 = none)
};

VN_GRAPHICS_NS_END

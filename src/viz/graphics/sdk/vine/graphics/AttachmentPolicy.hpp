#pragma once
#include "graphics_global.hpp"

#include <optional>
#include <vector>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>

VN_GRAPHICS_NS_BEGIN

/** @brief Load operation of one attachment (backend-neutral: a backend binds it to its API's spelling). */
enum class LoadOp : std::uint8_t
{
    Load,     // Keep what the attachment holds.
    Clear,    // Clear it to the pass' clear value.
    DontCare, // Contents are undefined and will be fully overwritten.
};

/** @brief Store operation of one attachment. */
enum class StoreOp : std::uint8_t
{
    Store,    // Keep the result for later readers.
    DontCare, // Nothing will read it back.
};

/**
 * @brief What ONE attachment does across a pass: what it loads before the first draw, what it stores afterwards.
 *
 * @details
 * - THE PAIR EVERY API FAMILY STATES PER ATTACHMENT: Vulkan's `VkRenderingAttachmentInfo`, D3D12's render-pass
 *   render-target description and Metal's attachment descriptor each carry a load and a store for ONE attachment -
 *   so the seam states the pair per attachment instead of a group boolean plus an exception list.
 * - A CLEAR VALUE IS NOT PART OF IT: what a `LoadOp::Clear` writes is stated beside the op (`AttachmentPolicy::color` /
 *   `extra_colors`), so this value stays small, copyable and comparable.
 * - `Load` on an attachment that holds nothing is not honoured as a load: the backend substitutes `Clear`, because
 *   there is no picture to keep (the rule the group spelling of `AttachmentPolicy` already follows).
 * - DEPTH AND STENCIL ARE ONE PAIR: Vulkan's dynamic rendering states one load/store for both aspects, and that is the
 *   floor this seam rests on. A family that separates them (D3D12's depth/stencil beginning access) applies this pair
 *   to both until a stencil user exists - separate stencil ops would be an extension point with no consumer (`G8`).
 */
struct AttachmentOps {
    /// What the attachment loads before the first draw.
    LoadOp load{ LoadOp::Clear };
    /// What the attachment's contents are worth after the pass.
    StoreOp store{ StoreOp::Store };
};

/**
 * @brief What a pass does to its target's attachments: what each loads, what a Clear writes, what each stores.
 *
 * @details
 * - A PASS STATES ONE OF THESE, and the frame value carries the same type (PassDesc::attachments -> 
 *   PassDraw::attachment_policy): the declaration and the resolved fact are ONE value, so no reader has to learn a
 *   translation between two spellings of the same six fields.
 * - TWO INDEPENDENT DIMENSIONS: @ref clear_color and @ref clear_depth say WHICH attachments this pass resets, and
 *   they are not one flag because a HUD overlay needs exactly one of them - "reset the depth, keep the picture
 *   underneath" is @ref depthOnly(), and that pass then occludes itself correctly without ever clearing what it is
 *   drawn over. Neither dimension implies the other: a policy that clears no colour clears no depth unless it says so.
 * - PER ATTACHMENT: @ref color is attachment 0's clear and @ref extra_colors carries the ones the pass states
 *   for the rest, in attachment order. An attachment nobody states a colour for is left TRANSPARENT BLACK
 *   (0,0,0,0) until a fragment writes it - that is the contract, not an omission: it lets a consumer tell
 *   "nothing was drawn here" from the stored data itself (the deferred-lighting program reads a stored view
 *   position of ~0 as background). A pass that wants a G-buffer's normal image cleared to (0,0,1,0) states it
 *   there instead of painting every attachment one colour. One that cannot honour these must report it rather
 *   than clearing differently.
 * - PER ATTACHMENT, LOAD AND STORE: @ref color_ops / @ref depth_op state the pair ONE attachment uses, so a pass may
 *   keep one attachment while clearing another and store a third as `DontCare` - a G-buffer or a HUD does exactly
 *   that. Left empty, the group flag above decides every attachment, which is the ordinary spelling.
 * - DEPTH IS A FLAG, NOT A VALUE: every backend clears depth to its own far plane (reverse-Z here, far = 0 -
 *   see Camera), so a value here would be a second place to get the clip convention wrong.
 * - WHAT A TARGET KEEPS IS THE TARGET'S FACT, and ONE RULE answers both kinds: a pass keeps an attachment when an
 *   earlier pass put a picture there and this pass does not reset that dimension. The two kinds differ in that ONE
 *   input:
 *   - an OFF-SCREEN target keeps what an earlier pass wrote - of this frame or an earlier one - so a pass that
 *     states no policy gets the picture;
 *   - the WINDOW's acquired image holds nothing a pass may keep until the frame's FIRST window pass writes it (its
 *     content before that belongs to the presentation engine), so that pass CLEARS both attachments whatever it
 *     states; from then on the frame's earlier window passes ARE that picture, and a later pass keeps what they
 *     wrote unless it resets the dimension - a later COLOUR clear is a stated dimension like any other and clears.
 *   A backend that cannot honour a request reports it rather than clearing differently (see
 *   DiagnosticCategory::UnsupportedRequest), and a pass that needs a picture no target keeps states it differently
 *   (a previous frame's depth needs an off-screen target to hold it).
 * - A CLEAR COVERS THE WHOLE ATTACHMENT: it is a load operation on the image, not a draw confined to this pass'
 *   viewport or scissor. A HUD that must reset depth only inside its rectangle writes depth there instead of
 *   clearing.
 * - It lives with the rest of a pass' description, not with the backend interface: a backend is one of its
 *   readers, and it resolves the two dimensions into its own load/store vocabulary.
 *
 * @note
 * - A DEFAULT-CONSTRUCTED policy IS the default clear: both dimensions reset, attachment 0 to the module's
 *   #333333 grey (@ref defaultClearColor). The ABSENCE of this value (`std::optional<AttachmentPolicy>`) means
 *   the KIND's policy (a Scene pass clears both, a full-screen pass clears neither), while a stated policy that
 *   clears nothing (see drawOver()) is carried by the frame value as no policy - the difference between
 *   "clears nothing" and "says nothing" stays where a reader can see it.
 */
struct AttachmentPolicy {
    /** @brief A policy that clears both dimensions: what an ordinary frame start and an off-full-screen pass state. */
    AttachmentPolicy() = default;

    /** @brief A policy that clears the colour attachments to @p in_color and the depth when @p with_depth.
     *
     * @details
     * - The ordinary spelling, and the one a host reads as "clear to this colour, and keep/drop depth". The depth
     *   half is a PARAMETER rather than something derived from the colour, because a policy that clears colour does
     *   not imply anything about depth (see the class note's two dimensions).
     *
     * @param in_color    What attachment 0 is cleared to (linear).
     * @param with_depth  Whether the depth attachment is cleared as well.
     */
    AttachmentPolicy(const Colorf& in_color, bool with_depth)
      : clear_depth(with_depth)
      , color(in_color)
    {}

    /**
     * @brief The spelling of the second dimension alone (see the class note): the colour the pass is drawn over is
     *   KEPT, so the pass occludes itself against its own depth without ever washing out the picture underneath.
     *
     * @return A policy that clears depth and keeps the colour.
     */
    static AttachmentPolicy depthOnly() noexcept
    {
        AttachmentPolicy policy;
        policy.clear_color = false;
        return policy;
    }

    /**
     * @brief The spelling of the first dimension alone: the colour attachments are cleared and the depth is KEPT.
     *
     * @details
     * - What a composite that presents over a depth buffer it does not own states, and what a full-screen picture
     *   means when it wants the frame's empty colour written before it shades. It exists as a NAME because the
     *   two dimensions are independent (see the class note): "clear the colour" must not be written as "clear the
     *   colour and hope the depth flag was not implied".
     *
     * @param in_color What attachment 0 is cleared to, or unset for the module's default (see defaultClearColor).
     * @return A policy that clears colour and keeps the depth.
     */
    static AttachmentPolicy colorOnly(const Colorf& in_color = defaultClearColor()) noexcept
    {
        AttachmentPolicy policy;
        policy.clear_depth = false;
        policy.color       = in_color;
        return policy;
    }

    /**
     * @brief The policy that clears NOTHING: it draws over whatever the target already holds.
     *
     * @details
     * - The same announcement as leaving PassDesc::attachments unset for a pass whose KIND would not clear, stated
     *   explicitly for the pass whose kind WOULD: a Scene pass that composites (a blended pass, a background) says
     *   this, and the frame value then carries no policy at all (see statesAnything).
     * - A shadow pass or a map pass that writes depth needs no such statement: its kind's default is what it wants.
     *
     * @return A policy with both dimensions off and no per-attachment op.
     */
    static AttachmentPolicy drawOver() noexcept
    {
        AttachmentPolicy policy;
        policy.clear_color = false;
        policy.clear_depth = false;
        return policy;
    }

    /**
     * @brief Gets the colour attachment 0 is cleared to when a policy states none: the module's #333333 grey.
     *
     * @details
     * - THE ONE SPELLING OF THE MODULE'S DEFAULT CLEAR. It is the value the main window pass was written against (an
     *   opaque dark grey), STATED IN THE SPACE IT IS SEEN IN and decoded once: a host or a designer picks #333333,
     *   and the engine needs the linear light that produces it. Writing the linear number directly (0.0331) would
     *   hide where it came from; keeping the bytes and dividing by 255 in a backend would be a different colour on
     *   every sRGB target.
     * - It is also what makes "a pass that says nothing" and "a pass that states the default policy" answer the same
     *   question with the same number, which is why the value lives on the policy rather than in the engine.
     * - A FUNCTION RATHER THAN A CONSTANT: the value comes out of the sRGB curve, which is not `constexpr`, and a
     *   function-local static keeps this type header-only with no symbol to export.
     *
     * @return The linear grey (0.0331, 0.0331, 0.0331, 1.0).
     */
    static const Colorf& defaultClearColor() noexcept
    {
        static const Colorf grey = Color(51, 51, 51, 255).toLinear();
        return grey;
    }

    /**
     * @brief Gets whether this policy states anything at all about the attachments.
     *
     * @details
     * - A policy that clears neither dimension and states no per-attachment op says exactly what the ABSENCE of a
     *   policy says - "draw over what is there" - so a reader that has to tell "this pass announces an attachment
     *   fact" from "this pass announces none" asks here instead of restating the four conditions
     *   (`RenderPass::attachmentPolicy`).
     * - Stated OPS count even with both flags false: "load both, store one, discard a third" is a statement a backend
     *   must receive (see @ref color_ops).
     *
     * @return true when either dimension clears, or a per-attachment op is stated.
     */
    bool statesAnything() const noexcept
    {
        return clear_color || clear_depth || !color_ops.empty() || depth_op.has_value();
    }

    /// Whether the COLOUR attachments are cleared; @ref color is what attachment 0 receives.
    bool clear_color{ true };
    /// Whether the DEPTH attachment is cleared, to the backend's reverse-Z far plane (see the class note).
    bool clear_depth{ true };
    /// Colour attachment 0 is cleared to (the only colour a single-attachment target reads).
    ///
    /// LINEAR light, and the only spelling this module takes: an encoded colour is decoded by whoever holds it
    /// (`Color::toLinear()`), because a conversion here would be the engine handling an encoding it cannot see the
    /// source of. Alpha is a coverage fraction and is not encoded in either direction.
    Colorf color{ defaultClearColor() };
    /// Colours for attachments 1..N-1, in attachment order (see the per-attachment note above).
    ///
    /// An absent entry is transparent black, which is what an auxiliary attachment (normals, ids) means by
    /// "nothing here". A target with more attachments than entries clears the rest to that same value.
    std::vector<Colorf> extra_colors;
    /// Per-attachment load/store ops for the colour attachments, in attachment order.
    ///
    /// EMPTY means the group spelling decides every attachment: @ref clear_color chooses Clear-or-Load and every
    /// attachment stores its result. An entry overrides the group for THAT attachment; an entry past the set's colour
    /// count is ignored. The clear VALUE stays in @ref color / @ref extra_colors - this vector says only what happens,
    /// never what a Clear writes. A `DontCare` load leaves the previous contents undefined, so a pass that BLENDS
    /// against the attachment (or reads it in a shader) must state `Load`.
    std::vector<AttachmentOps> color_ops;
    /// The depth attachment's load/store ops, or nullopt for the group spelling: @ref clear_depth chooses
    /// Clear-or-Load and the depth stores its result.
    std::optional<AttachmentOps> depth_op;
};

VN_GRAPHICS_NS_END

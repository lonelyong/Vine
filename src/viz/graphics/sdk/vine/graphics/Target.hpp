#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "RenderTarget.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A device-pixel extent: the two numbers a transient target is sized to when the frame's area is not the answer.
 *
 * @details
 * - A VALUE, so "the size the declaration states" and "the size the frame lays out on" are different by TYPE rather
 *   than by the magic 0 the declaration used to carry (see Target::extent): unset means the frame's area, and a
 *   stated extent is the number itself.
 * - No mechanism: the only consumer is a transient target's build today; a second consumer (a partial readback) gets
 *   the same two ints, not a new rectangle type.
 */
struct VN_GRAPHICS_API Extent {
    /// Width in DEVICE pixels.
    int width{ 0 };
    /// Height in DEVICE pixels.
    int height{ 0 };
};

/**
 * @brief The shape a transient target is built at: its colour attachments, depth and sampleability (see Target).
 *
 * @details
 * - A transient is declared rather than created: the pass says what IMAGE it needs, and the frame's compile allocates
 *   the attachment, keys it by (identity, shape), reuses it while the declaration holds, and lets it go when the
 *   declaration goes away (see RenderEngine::transientTargetCount).
 * - The extent is NOT here: it belongs to the declaration beside the shape (see Target::extent), because "unset =
 *   the frame's area" is a statement about the frame, not about the image's format.
 */
struct VN_GRAPHICS_API TransientShape {
    /// Colour attachments, in attachment order (empty means depth-only).
    std::vector<RenderTarget::ColorFormat> colors{ RenderTarget::ColorFormat::RGBA8 };
    /// Depth attachment, or unset for none.
    std::optional<RenderTarget::DepthFormat> depth{ RenderTarget::DepthFormat::D24 };
    /// Whether the depth attachment ends up sampleable (see RenderTarget::setDepthPromotion).
    bool depth_promotion{ true };
};

/**
 * @brief WHERE one pass draws: the window, an explicit target the host owns, or a transient it declares by identity.
 *
 * @details
 * - ONE FACT, THREE FORMS, AND THE FORM IS THE ONLY THING THAT CAN VARY: the fields are PRIVATE and the three
 *   factories are the whole way to build one, so "an explicit target beside a transient name" or "an extent on the
 *   window" is not a state a value can hold - it is not a mistake to detect but a spelling that does not compile.
 *   @ref kind is what a reader switches on, and each accessor answers only for its own form (null / empty / unset
 *   otherwise).
 * - `Window` is the default and the ordinary case: the pass draws into the frame's presenting surface (no target
 *   object exists for it), so @ref Target{} is the value and @ref window() the spelling that names it.
 *   `Explicit` is a target the host created and keeps (see RenderTarget); `Transient` is the pass saying WHAT it
 *   needs - the compile allocates it, shares it with every pass declaring the same identity and shape, and is the
 *   one that hands the resolved target back (see RenderPass::renderTarget).
 * - The compile no longer rewrites this declaration with the target it resolved: "I asked for a transient" and "the
 *   target that answered it" are two facts, and only the first belongs to the declaration (see RenderPass).
 * - WHAT A VALUE CAN STILL GET WRONG IS A MISSING PAYLOAD, and only that: an explicit form with a null target, or a
 *   transient identity nobody could key (an empty `String`). Both are facts of a FIELD rather than of a form, so
 *   `validatePlan` reports them (`InvalidTarget`) exactly as it reports an empty pass name - and neither is "repaired"
 *   into another form, because a target the host meant to bake off screen must not become the window (`G4`).
 *
 * @note
 * - One target one value, not a `RenderTarget*` beside a name: the old `writes` / `writes_image` / `writes_shape`
 *   triple could state two of them at once, which is why every reader needed a precedence rule. Closing the fields
 *   is what deleted that rule and the check that enforced it (`graphics-architecture.md` 2.22).
 */
class VN_GRAPHICS_API Target {
  public:
    /**
     * @brief Which form this target takes; it says which accessor below is meaningful.
     */
    enum class Kind : std::uint8_t
    {
        Window,    // The frame's presenting surface (no target object).
        Explicit,  // A target the host owns (see target).
        Transient, // A target the compile allocates from name / extent / shape.
    };

  public:
    /// @brief Builds the window form: the pass draws into the frame's presenting surface.
    Target() = default;

  public:
    /**
     * @brief Builds the window form by name.
     *
     * @details
     * - The same value @ref Target{} is. It exists so a declaration that switches between the three forms states each
     *   one with a word rather than leaving the ordinary case as a silent default.
     *
     * @return The window form.
     */
    static Target window() noexcept
    {
        return Target{};
    }

    /**
     * @brief Builds an explicit target (the form a host that owns its target states).
     *
     * @details
     * - A NULL @p target stays the explicit form with no payload, and `validatePlan` refuses it (`InvalidTarget`):
     *   answering the window instead would draw a picture the host meant to bake off screen into the surface, which
     *   is the one repair a declaration must never make for its author (see the class note).
     *
     * @param target The target the pass draws into (see RenderTarget).
     * @return The explicit form naming @p target.
     */
    static Target explicitTarget(sptr<RenderTarget> target)
    {
        Target value;
        value.kind_   = Kind::Explicit;
        value.target_ = std::move(target);
        return value;
    }

    /**
     * @brief Builds a transient target declared by identity, with an optional shape and extent.
     *
     * @param identity The stable identity the compile keys the target by (an empty one publishes a target nothing can
     *                 be keyed by, which `validatePlan` refuses: see the class note).
     * @param shape    The attachment shape, or unset for the default (RGBA8 + D24, sampleable).
     * @param extent   The device-pixel extent, or unset for the frame's area size.
     * @return The transient form naming @p identity.
     */
    static Target transient(String identity, std::optional<TransientShape> shape = {}, std::optional<Extent> extent = {})
    {
        Target value;
        value.kind_   = Kind::Transient;
        value.name_   = std::move(identity);
        value.shape_  = std::move(shape);
        value.extent_ = extent;
        return value;
    }

  public:
    /**
     * @brief Gets the form this target states (see Kind).
     *
     * @return The form this target states (see Kind).
     */
    Kind kind() const noexcept
    {
        return kind_;
    }

    /**
     * @brief Gets whether this states the window (draws into the frame's presenting surface).
     *
     * @return True when this states the window (draws into the frame's presenting surface).
     */
    bool isWindow() const noexcept
    {
        return kind_ == Kind::Window;
    }

    /**
     * @brief Gets whether this states an explicit target.
     *
     * @return True when this states an explicit target.
     */
    bool isExplicit() const noexcept
    {
        return kind_ == Kind::Explicit;
    }

    /**
     * @brief Gets whether this declares a transient target by identity.
     *
     * @return True when this declares a transient target by identity.
     */
    bool isTransient() const noexcept
    {
        return kind_ == Kind::Transient;
    }

    /**
     * @brief Gets the target an explicit form names, or null for the other forms.
     *
     * @details
     * - BORROWED (`G4`): the target belongs to the declaration's owner - the host that created it - and outlives
     *   every read of this value. The pass that draws into it applies its depth-view edge through this pointer
     *   (see PassDesc::depth_view), which is the one write a reader makes.
     *
     * @return The target, or null when this is not the explicit form.
     */
    rptr<RenderTarget> target() const noexcept
    {
        return target_.get();
    }

    /**
     * @brief Gets the identity the compile keys a transient form by, or empty for the other forms.
     *
     * @return The identity the compile keys a transient form by, or empty for the other forms.
     */
    const String& name() const noexcept
    {
        return name_;
    }

    /**
     * @brief Gets a transient form's device-pixel extent, or nullopt for the frame's area (and for the other forms).
     *
     * @return The transient form's device-pixel extent, or `std::nullopt` for the frame's area (and for the other forms).
     */
    const std::optional<Extent>& extent() const noexcept
    {
        return extent_;
    }

    /**
     * @brief Gets a transient form's attachment shape, or nullopt for the default (and for the other forms).
     *
     * @return The transient form's attachment shape, or `std::nullopt` for the default (and for the other forms).
     */
    const std::optional<TransientShape>& shape() const noexcept
    {
        return shape_;
    }

    /**
     * @brief Gets whether this value states something the compile can use.
     *
     * @details
     * - TWO QUESTIONS, and both are about a FIELD rather than about the form: an explicit form whose target is null
     *   has nothing to draw into, and a transient form whose identity is empty keys nothing. Closuring the fields
     *   removed the third question - "does this state two forms at once" - because no combination of factories can.
     * - The plan refuses a false answer (`InvalidTarget`) instead of building a row under `""` or drawing into
     *   whatever a null target happened to mean.
     *
     * @return true when every form-specific field this states is filled.
     */
    bool isValid() const noexcept
    {
        if (isExplicit()) {
            return target_ != nullptr;
        }
        if (isTransient()) {
            return !name_.empty();
        }
        return true;
    }

  private:
    /// The form this target states.
    Kind kind_{ Kind::Window };
    /// Explicit: the target the host owns (null for the other forms).
    sptr<RenderTarget> target_{};
    /// Transient: the stable identity the compile keys the target by (empty for the other forms).
    String name_{};
    /// Transient: the DEVICE-pixel extent to build at, or unset for the frame's area (empty for the other forms).
    std::optional<Extent> extent_{};
    /// Transient: the attachment shape to build, or unset for the default (empty for the other forms).
    std::optional<TransientShape> shape_{};
};

VN_GRAPHICS_NS_END

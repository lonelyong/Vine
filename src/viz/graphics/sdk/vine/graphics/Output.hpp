#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <utility>

#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "ImageRef.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief WHAT one pass publishes for later passes: a name, and at most one promise about what that name covers.
 *
 * @details
 * - THE OUTPUT IS ONE FACT. A pass used to publish by name (`output_name`), promise a whole target
 *   (`output_target`) and promise one image (`output`) in three fields that could disagree; the B14 batch replaced
 *   them with this value, and the KIND now says which of the two promises is live - so "promises both" is not a shape
 *   a value can hold, exactly as `Target` and `ImageInput` already answer "which form is this" for their own facts.
 * - THE WHOLE-TARGET CLAIM HAS NO TARGET OF ITS OWN: it is the target the pass DRAWS INTO (see PassDesc::target),
 *   so "publishes a target it does not render into" is not a wiring mistake to report - it is unrepresentable. A
 *   pass that draws into the window has no target to promise, which the plan reports.
 * - The fine claim (image()) is the same `ImageRef` a consumer names: producer and consumer point at ONE object,
 *   so a hand-off cannot be mistyped (see ImageRef). Binding it to a target the pass does not draw into is reported
 *   by the wiring check.
 *
 * @note
 * - The DEFAULT (#Kind::None with an empty name) publishes nothing and claims nothing, which is what a pass that
 *   only draws states.
 * - THE NAME AND THE CLAIM ARE TWO FACTS, and neither implies the other: a pass publishes a name for consumers to
 *   resolve (see FrameResources), and SEPARATELY claims which images that name is about. A claim with no name is a
 *   real shape (the built-in shadow map: everybody samples the target it owns, and nothing resolves it by name), and
 *   a name with no claim is the other one (a consumer can find the target, and no one has said which images of it
 *   the pass promises).
 */
struct VN_GRAPHICS_API Output {
    /**
     * @brief What this name covers; it says whether image() is meaningful.
     */
    enum class Kind : std::uint8_t
    {
        None,        // Publishes the name and promises nothing about what it covers.
        WholeTarget, // The name covers the WHOLE of the target the pass draws into (every colour attachment).
        Image,       // The name covers ONE image (see image()): a target's attachment, or its depth.
    };

    /** @brief Constructs the default: publishes nothing and claims nothing. */
    Output() = default;

    /**
     * @brief Claims the whole of the target the pass draws into, published under @p name.
     *
     * @param name The registry key later passes consume the output by, or empty to claim without publishing a key.
     * @return The declaration.
     */
    static Output wholeTarget(String name)
    {
        Output output;
        output.kind_ = Kind::WholeTarget;
        output.name_ = std::move(name);
        return output;
    }

    /**
     * @brief Claims the whole of the target the pass draws into, publishing NO name.
     *
     * @details
     * - The built-in shadow map's shape: a consumer samples the target by identity (see ImageInput::byTarget), so a
     *   registry key would be a second way to find one image. The claim is still stated, because it is what makes the
     *   image's ownership checkable (a second pass claiming the same image is reported - see RenderEngine).
     *
     * @return The declaration.
     */
    static Output wholeTarget()
    {
        Output output;
        output.kind_ = Kind::WholeTarget;
        return output;
    }

    /**
     * @brief Publishes @p name and claims nothing about what it covers.
     *
     * @details
     * - The name is a registry key a consumer resolves (see FrameResources); saying nothing about which images it is
     * about is a complete statement, not a half one - what the other two factories add is the claim.
     *
     * @param name The registry key later passes consume the output by (must not be empty).
     * @return The declaration, or the default when @p name is empty.
     */
    static Output nameOnly(String name)
    {
        Output output;
        if (!name.empty()) {
            output.kind_ = Kind::None;
            output.name_ = std::move(name);
        }
        return output;
    }

    /**
     * @brief Claims one image of the target the pass draws into, publishing NO name.
     *
     * @param image The one image this pass claims; a null image claims nothing, so the result is the default.
     * @return The declaration.
     */
    static Output oneImage(sptr<ImageRef> image)
    {
        Output output;
        if (image != nullptr) {
            output.kind_  = Kind::Image;
            output.image_ = std::move(image);
        }
        return output;
    }

    /**
     * @brief Claims one image of the target the pass draws into, published under @p name.
     *
     * @param name  The registry key later passes consume the output by, or empty to claim without publishing a key.
     * @param image The one image this pass claims; a null image claims nothing, so the result is the default.
     * @return The declaration.
     */
    static Output oneImage(String name, sptr<ImageRef> image)
    {
        Output output;
        if (image != nullptr) {
            output.kind_  = Kind::Image;
            output.name_  = std::move(name);
            output.image_ = std::move(image);
        }
        return output;
    }

    /**
     * @brief Gets which promise this name carries (see Kind).
     *
     * @return Which promise this name carries (see Kind).
     */
    Kind kind() const noexcept
    {
        return kind_;
    }

    /**
     * @brief Gets the name later passes consume the output by (empty = this pass publishes nothing).
     *
     * @return The name later passes consume the output by (empty = this pass publishes nothing).
     */
    const String& name() const noexcept
    {
        return name_;
    }

    /**
     * @brief Gets the ONE image this pass promises, or null for none (engaged when kind() is #Kind::Image).
     *
     * @return The ONE image this pass promises, or null for none (engaged when kind() is #Kind::Image).
     */
    rptr<ImageRef> image() const noexcept
    {
        return image_.get();
    }

    /**
     * @brief Gets whether this output publishes a name at all.
     *
     * @return true when name() is not empty (which is not the same question as whether it claims images:
     *         see kind()).
     */
    bool publishes() const noexcept
    {
        return !name_.empty();
    }

  private:
    Kind                    kind_{ Kind::None }; // Which promise this name carries.
    String                  name_{};              // The name later passes consume the output by.
    sptr<ImageRef> image_{};             // The ONE image this pass promises (see Kind::Image).
};

VN_GRAPHICS_NS_END

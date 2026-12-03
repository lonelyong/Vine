#pragma once
#include "graphics_global.hpp"

#include <span>
#include <vector>

#include <vine/raw_ptr.hpp>

#include "RenderPass.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderTarget;
class ShaderProgram;

/**
 * @brief A full-screen (screen-space) pass: it draws a published target's images through a PROGRAM.
 *
 * @details
 * - It renders no scene geometry: it samples the inputs it received (@ref RenderPass::resolveInputTextures)
 *   and draws a full-screen triangle through its fragment program (PassDesc::program_override) into this pass's output target -
 *   or the backbuffer when no target is set - optionally into a sub-viewport rectangle (PassDesc::viewport).
 * - A PROGRAM IS REQUIRED and there is no implicit one: a pass with no program draws NOTHING (reported once
 *   at wiring time). The common cases have SDK programs (BuiltinShaders::fullscreenCopyProgram for a copy,
 *   deferredLightProgram for deferred lighting); anything else is a program the host writes - the picture is
 *   something the host stated, never something a backend filled in.
 */
class VN_GRAPHICS_API FullscreenPass : public RenderPass {
    VN_OBJECT_META_DECL;

  public:
    /** @brief Constructs a full-screen pass.
     *
     * The kind is what makes it a full-screen pass: it draws through a program over its resolved inputs, and it clears
     * nothing by default (it composites over what an earlier pass already wrote) - both facts follow from the kind
     * rather than from a setting this constructor would have to state.
     */
    FullscreenPass();

    ~FullscreenPass() override;

  public:
    /** @brief Gets the resolved source target this pass samples.
     *
     * @return The source, or null when nothing resolved yet.
     */
    raw_ptr<RenderTarget> sourceTarget() const;

    /** @brief Gets the pass's fullscreen fragment program.
     *
     * @return The program, or null when unset.
     */
    raw_ptr<ShaderProgram> program() const;

    /** @brief Receives the engine-resolved input sources.
     *
     * Stores the first resolved PRODUCED target (an `ImageSource::Kind::Image` or `Kind::Target` declaration) as the source
     * to sample. Imported textures in the same input list take the sampler bindings after the source's picture set,
     * in declaration order - the source's colour attachments at 0..C-1, its sampleable depth at C, then the imports
     * (design `graphics-rendering.md` F14). A declaration the picture set leaves no binding for is reported and its
     * binding samples the 1x1 stand-in.
     *
     * @param inputs Resolved input sources in declaration order (borrowed).
     */
    void resolveInputTextures(std::span<const ImageSource> inputs) override;

    /** @brief Describes the full-screen pass: nothing until a source resolved, then one full-screen draw.
     *
     * @details
     * - A full-screen pass is content-agnostic, so a null @p scene is NOT its "nothing to issue" - a pass whose
     *   input never resolved is (its own gate, stated here). Without a program or a camera it still
     *   describes what it is and where, and issues NO draw: both are reported at wiring time, so the
     *   picture is never a substitute the backend chose.
     *
     * @param scene Content scene (only its lights matter here; null announces no lights).
     * @param out   Receives the description.
     * @return true when a source resolved to sample; false when this pass issues nothing at all.
     */
    bool describe(raw_ptr<Scene> scene, PassDraw& out) override;

    /** @brief Answers whether the entry describe() will announce changes this pass' target (see RenderPass).
     *
     * @details
     * - The same gate, one step earlier: a full-screen pass announces nothing until an input it could sample EXISTS,
     *   and an imported texture is never a source (resolveInputTextures keeps only the produced ones), so a
     *   declaration whose inputs are all textures writes nothing.
     * - Past that gate the pass writes when a program AND a camera make its packet, or when it states a policy -
     *   the depth clear a HUD owns inside its own rectangle is the one a full-screen pass states.
     *
     * @return true when the pass draws through its program, or announces an attachment policy.
     */
    bool writesTarget() const noexcept override;

  private:
    /// Source texture sampled by this pass (borrowed; the engine registry keeps it alive).
    raw_ptr<RenderTarget> source_ = nullptr;
};

using FullscreenPassPtr = intrusive_ptr<FullscreenPass>;

VN_GRAPHICS_NS_END

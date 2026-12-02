#pragma once

#include <cstddef>
#include <optional>

#include <vine/intrusive_ptr.hpp>
#include <vine/raw_ptr.hpp>

#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>

VN_GRAPHICS_NS_BEGIN

class Camera;
class Light;
class Material;
class RenderTarget;
class Scene;
class ShaderProgram;

namespace detail
{

/**
 * @brief The implementation behind BuiltinPipeline::build(): recipes, not a public concept.
 *
 * @details
 * - It exists because a build has work that belongs to ONE build: the shadow count it must report on, and the
 *   background scene it derives from the request. The host-facing entry is the static
 *   BuiltinPipeline::build(engine, desc, owner), so no builder object has to be stored.
 * - THE REQUEST IS A PARAMETER, not a copy on this object: the recipes read `BuiltinPipelineDesc` directly, so a
 *   field has one home and a reader never has to ask which of two copies is authoritative.
 * - Everything here is behaviour, not state a host can observe: the request lives in BuiltinPipelineDesc, the result
 *   in PassChain, and the engine's registry is the only registration. It needs no friendship and no private access:
 *   everything it states on the chain is the public verb a host would use.
 */
class BuiltinPipelineBuilder {
  public:
    /** @brief Constructs a builder targeting @p engine (borrowed; may be null, then nothing builds). */
    explicit BuiltinPipelineBuilder(raw_ptr<RenderEngine> engine, const void* owner = nullptr);

    /** @brief Assembles @p desc into a chain whose rows are declared but NOT yet applied (see BuiltinPipeline::build). */
    intrusive_ptr<PassChain> build(const BuiltinPipelineDesc& desc);

  private:
    /** @brief Declares the forward path's passes into @p chain. */
    bool buildForwardPath(PassChain& chain, const BuiltinPipelineDesc& request);

    /** @brief Declares the deferred path's passes (G-buffer + lighting) into @p chain. */
    bool buildDeferredPath(PassChain& chain, const BuiltinPipelineDesc& request);

    /** @brief Declares the depth-only shadow pass a casting light asks for, and returns its map. */
    intrusive_ptr<RenderTarget> buildShadowPass(PassChain& chain, const intrusive_ptr<const Light>& light, const BuiltinPipelineDesc& request);

    /**
     * @brief Declares the background's pass: the window on the forward path, the composite (against the G-buffer's
     *        depth) on the deferred one.
     *
     * @details
     * - ONE place states the placement the whole feature is about: after the shading, before every other
     *   forward-only pass, with the depth test on and no depth write, and drawn by skyboxProgram() with
     *   skyboxRenderState() (both stated by the scene it draws, see makeBackgroundScene).
     * - A background that has no environment yet (`BackgroundOptions::map` null) declares the SAME row with
     *   `enabled = false`: the picture behaves as if there were none (what a pixel holds is the path's own answer)
     *   and BuiltinPipeline::setBackgroundMap turns it on without a rebuild.
     *
     * @param request     The build's request (its background and camera are what this row states).
     * @param target      The target it draws into; null draws into the window.
     * @param depth_owner The target whose depth it tests against when @p target is a composite (the G-buffer).
     * @return The declaration (see PassDesc).
     */
    PassDesc
    backgroundPassDesc(const BuiltinPipelineDesc& request, const intrusive_ptr<RenderTarget>& target, const intrusive_ptr<RenderTarget>& depth_owner) const;

    /** @brief Declares the optional HUD overlays into @p chain (see addOverlay). */
    bool attachOverlays(PassChain& chain, const BuiltinPipelineDesc& request);

    /** @brief The size an off-screen target this recipe bakes is declared at (see offscreen_width). */
    struct OffscreenExtent {
        int width{ 0 };
        int height{ 0 };
    };

    /**
     * @brief Answers the size the Deferred targets and the multisampled Forward picture are built at.
     *
     * @details
     * - ONE rule for every off-screen target a recipe bakes: the request's stated size, else the engine's surface,
     *   else a fixed 640 x 360 (a chain may be built before a surface exists).
     *
     * @param request The build's request (its offscreen_width / offscreen_height are the first answer).
     * @return The extent in pixels.
     */
    [[nodiscard]] OffscreenExtent offscreenExtent(const BuiltinPipelineDesc& request) const;

    /**
     * @brief Answers whether the device can build the shape this build is about to bake, reporting the refusal.
     *
     * @details
     * - ONE QUESTION, BOTH TERMS: "can this device build the shape I am about to create" has two answers - the sample
     *   count and the extent - and a build that pre-checks one field while leaving the other to the backend turns the
     *   rule into a property of whoever wrote the field (see `Capabilities::limits`). Each term reports its own code
     *   and its own requested / supported pair, so a host can act on either.
     * - Nothing is claimed before a device exists: `capabilities()` answers the neutral value until there is one, and
     *   the backend's own refusal is the answer then (a chain may be built before a surface is up).
     *
     * @param extent  The size the off-screen targets would be built at (see offscreenExtent).
     * @param samples The sample count they would be drawn with (1 for a single-sampled build).
     * @return true when the device can build that shape (or has not stated one yet); false after reporting why not.
     */
    bool validateOffscreenShape(const OffscreenExtent& extent, std::uint32_t samples) const;

    /**
     * @brief Reports one request this build REFUSED (the cause is the recipe's, not the device's).
     *
     * @details
     * - The one place a builder states a coded report, so "a request cannot be assembled" reads the same whichever
     *   recipe refused it (see EngineDiagnostics' engineProblem, the shape the diagnostic gate scans for).
     *
     * @param code    Stable identifier of the cause (`engine.*`, see scripts/diagnostic_codes.txt).
     * @param message The sentence (it names its subject too).
     * @param limit   The requested / supported pair, when the cause is a device limit a host acts on.
     */
    void reportBuildRefusal(const char8_t* code, String message, std::optional<DiagnosticLimit> limit = std::nullopt) const;

    /**
     * @brief Reports the shadow-casting lights this build did NOT honour.
     *
     * @details
     * - Three reasons, counted apart and each named in its own message: a SECOND caster (the chain builds one map),
     *   a POINT caster (six faces; backlog S6) and a path that has no lit shading to shadow.
     * - Silent when everything asked for was built - a report that fires on a request the chain honoured tells the
     *   host its picture is unshadowed while it is shadowed.
     * - Silent when the PICTURE shows no shadows at all (BuiltinPipelineDesc::shadows false): that is the host's own
     *   answer, not a gap.
     */
    void reportRequestedShadows(const BuiltinPipelineDesc& request) const;

  private:
    raw_ptr<RenderEngine> engine_;
    /// The scope the chain's rows belong to (see PassChain's constructor); null means "the chain is its own scope".
    const void* owner_{ nullptr };
    /// The scene the background pass draws, derived from the request and owned by the chain from the moment it is
    /// built (see BuiltinPipelineDesc::background).
    intrusive_ptr<Scene> background_scene_;
    /// Shadow passes THIS build created: a requested shadow that WAS built is not a gap to report.
    std::size_t shadows_built_ = 0;
};

} // namespace detail

VN_GRAPHICS_NS_END

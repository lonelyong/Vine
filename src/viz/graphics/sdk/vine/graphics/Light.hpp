#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/Ptr.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/math/Vector3.hpp>

#include "ContentId.hpp"

VN_GRAPHICS_NS_BEGIN

class Light;

/**
 * @brief Identifies the kind of a light source.
 *
 * @details
 * - The VALUES are the shading ABI's light tags (see `VineLightsBlock` in `shaders/vine_params.glsl`): the
 *   packed block stores one as a float per slot, so renumbering the enumerators would silently turn every
 *   point light into a directional one. They are written out for that reason, not for style.
 */
enum class LightType : std::uint8_t
{
    Ambient     = 0, // Constant, directionless fill light (not packed into the lights array).
    Directional = 1, // Parallel light from an infinite distance (e.g. the sun).
    Point       = 2, // Omni-directional light from a position.
    Spot        = 3, // Cone light from a position, along a direction.
};

/**
 * @brief Returns whether @p type carries a direction (directional or spot).
 *
 * @param type The light kind to ask about.
 * @return true when the light's direction is meaningful.
 */
constexpr bool lightTypeHasDirection(LightType type) noexcept
{
    return type == LightType::Directional || type == LightType::Spot;
}

/**
 * @brief Returns whether @p type carries a position (point or spot).
 *
 * @param type The light kind to ask about.
 * @return true when the light's position and range are meaningful.
 */
constexpr bool lightTypeHasPosition(LightType type) noexcept
{
    return type == LightType::Point || type == LightType::Spot;
}

/**
 * @brief Per-light shadow-map settings (value type).
 *
 * @details
 * - `resolution` and `bias` are consumed by the renderers that build and sample a shadow map.
 *
 * @note
 * - There is deliberately NO sampling-filter knob: the shadow term averages a fixed 3 x 3 tap grid
 *   (BuiltinShaders' shadow term, ShaderAbi.hpp's VineShadowBlock), so a filter setting would read as if it could
 *   choose something. A variable filter arrives together with the implementation that honours it, not before.
 * - `bias` is the CONSTANT half of the comparison's bias: the term adds a second, per-fragment term from the depth
 *   the receiver sweeps (see BuiltinShaders' shadow term), because a perspective map's reverse-Z depth needs a bias
 *   that grows with the slope where an orthographic one does not. Nothing here has to be set for that half.
 */
struct VN_GRAPHICS_API ShadowSettings {
    uint32_t resolution = 1024;   // Shadow-map side length in texels.
    float    bias       = 0.002f; // Depth bias used to avoid self-shadowing (the constant term; the slope term is fixed).
    float    strength   = 1.0f;   // How much occlusion dims the light: 1 = fully shadowed, 0 = the map changes nothing.
};

/**
 * @brief The widest spot cone, in degrees from the axis: `Light::outerConeAngle`'s ceiling.
 *
 * @details
 * - THE LIGHT'S DOMAIN IS [0, 90]: 90 degrees is a hemisphere, which glTF's `KHR_lights_punctual` allows for
 *   `outerConeAngle`. The shadow map is a separate concern: one perspective map covers a cone up to
 *   `kMaxSpotShadowConeDegrees` (`ChainPresets.hpp`); a wider spot still lights its full cone and builds no
 *   shadow map (the builder reports it), rather than the light being silently narrowed.
 */
inline constexpr double kMaxSpotConeDegrees = 90.0;

/**
 * @brief ONE light as a frame REMEMBERS it: its numbers plus an identity, never the object.
 *
 * @details
 * - THE LIGHT'S HALF OF THE FRAME'S VALUE CHANNEL, the same shape as `GeometryDescription` / `MaterialDescription`:
 *   a pass taking this value when it describes itself is what lets a frame record without reading a `Light` on the
 *   thread that records it (`Light::value()` is the one conversion, made where the light lives).
 * - `id` is the light's IDENTITY (a handle minted at construction, see LightId), used only to match a shadow map's
 *   statement of whose it is (`RenderTarget::shadowOf`) against the lights a draw packet announced. It is never
 *   dereferenced, and a released id answers "gone" - a recycled address cannot name somebody else's light.
 * - The fields are exactly what the shading block is built from (see LightAbi.hpp's `VineLightsBlock`); `Light`
 *   keeps one of these as its storage and `Light::value()` returns a copy, so the value a frame carries and the
 *   values a light states cannot drift. `type` is the ONE answer to which of direction / position are meaningful
 *   (see lightTypeHasDirection / lightTypeHasPosition), so no second flag can contradict it.
 * - THREAD [ANY-THREAD VALUE]: plain values, immutable once constructed and copied.
 */
struct VN_GRAPHICS_API LightValue {
    LightId         id{};                                    // The light's identity (null when the value names no light).
    bool            enabled{ false };                        // Disabled lights are not lit.
    LightType       type{ LightType::Ambient };              // Ambient / directional / point / spot.
    Colorf          color{};                                 // Linear colour.
    float           intensity{ 1.0F };                       // Intensity multiplier.
    vn::math::Vec3d direction{};                             // World-space direction (directional / spot lights).
    vn::math::Vec3d position{};                              // World-space position (point / spot lights).
    float           range{ 0.0F };                           // Distance at which the contribution reaches zero.
    double          inner_cone_degrees{ 0.0 };               // Spot cone's full-strength angle (degrees).
    double          outer_cone_degrees{ 0.0 };               // Spot cone's zero-strength angle (degrees).
    bool            cast_shadow{ false };                    // Light::isCastingShadow: the switch that makes it a caster.
    float           shadow_bias{ 0.0F };                     // ShadowSettings::bias: the map comparison's constant depth bias.
    float           shadow_strength{ 1.0F };                 // ShadowSettings::strength: how much an occluded pixel is dimmed.
};

/**
 * @brief A light source attached to a Scene.
 *
 * @details
 * - Lights live at SCENE level (not on a pass or a geometry node): a pass lights whatever scene it renders,
 *   so the same content is lit identically in the main, off-screen and shadow passes.
 * - All four kinds are shaded: directional (infinite, direction only), point (position + range), spot
 *   (position + direction + cone) and the ambient fill. A positional light's contribution falls to zero at
 *   its range, so the range is how a host bounds the cost of one light.
 * - SHADOWS: a directional caster gets a depth pass with an orthographic light camera, a spot caster one with a
 *   perspective camera taken from its cone; a POINT caster has none yet (it needs six faces of one shadow - see
 *   backlog S6), so `setCastShadow` on a point light has no effect today and the host's diagnostic channel says so.
 * - THREAD [CONTENT THREAD] (default): light edits and live reads belong to the content thread that owns the
 *   scene; the value another thread reads is the `LightValue` copy carried in the published frame value.
 */
class VN_GRAPHICS_API Light {
    VN_DISABLE_COPY_MOVE(Light);

  public:
    /** @brief Constructs an ambient light (white, full intensity). */
    Light();
    ~Light();

    /** @brief Creates an ambient light.
     *
     * @return The new light (white, full intensity, enabled).
     */
    static sptr<Light> createAmbient();

    /** @brief Creates a directional light.
     *
     * @param direction Light propagation direction (world space).
     * @return The new light (white, full intensity, enabled).
     */
    static sptr<Light> createDirectional(const vn::math::Vec3d& direction = vn::math::Vec3d(0.0, 0.0, -1.0));

    /** @brief Creates a point light at @p position.
     *
     * @param position World-space position.
     * @param range    Distance at which the light's contribution reaches zero (see setRange).
     * @return The new light (white, full intensity, enabled).
     */
    static sptr<Light> createPoint(const vn::math::Vec3d& position = vn::math::Vec3d(0.0, 0.0, 0.0), float range = 10.0F);

    /** @brief Creates a spot light at @p position, shining along @p direction.
     *
     * @details
     * - The cone is stated the way a UI states it: degrees from the axis, with a soft edge between the two.
     *
     * @param position    World-space position.
     * @param direction   World-space propagation direction.
     * @param inner_angle Angle from the axis where the cone is still at full strength (degrees).
     * @param outer_angle Angle from the axis where it has fallen to zero (degrees, >= inner_angle).
     * @param range       Distance at which the contribution reaches zero (see setRange).
     * @return The new light (white, full intensity, enabled).
     * @throws std::invalid_argument when the angles are non-finite or violate `0 <= inner <= outer <= 90`.
     */
    static sptr<Light>
    createSpot(const vn::math::Vec3d& position, const vn::math::Vec3d& direction, double inner_angle = 15.0, double outer_angle = 30.0, float range = 10.0F);

  public:
    /** @brief Gets this light's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION'S LAST LINE, released with the object, so a table that outlived the light reads
     *   "gone" instead of resolving to whatever is built at the same address next (see ContentId.hpp).
     *
     * @return The light id; never null for a constructed light.
     */
    LightId id() const noexcept;

    /** @brief Gets the light name.
     *
     * @return The name (empty when never set).
     */
    String name() const;

    /** @brief Sets the light name.
     *
     * @param name Light name.
     */
    void setName(const String& name);

    /** @brief Gets the light's type.
     *
     * @return The light type (see LightType).
     */
    LightType type() const;
    /** @brief Returns whether the light contributes to shading.
     *
     * @return true when the light is enabled.
     */
    bool isEnabled() const;

    /** @brief Sets whether the light contributes to shading.
     *
     * @param enabled True to enable the light (the default).
     */
    void setEnabled(bool enabled);

    /** @brief Gets the light colour (RGB, A ignored).
     *
     * @return The colour.
     */
    Colorf color() const;

    /** @brief Sets the light colour.
     *
     * @param color RGB colour with components in [0, 1].
     */
    void setColor(const Colorf& color);

    /** @brief Gets the light intensity multiplier.
     *
     * @return The multiplier (1 is neutral).
     */
    float intensity() const;

    /** @brief Sets the light intensity multiplier.
     *
     * @param intensity Multiplier; 1 is the neutral value.
     */
    void setIntensity(float intensity);

    /** @brief Returns whether the light is directional (has a direction).
     *
     * @return true for directional and spot lights.
     */
    bool hasDirection() const;

    /** @brief Gets the light propagation direction (world space).
     *
     * @details
     * - Only meaningful for a light that has one (directional and spot - see hasDirection()): the packer writes
     *   zero for a point light, so a point light's direction reaches no stage.
     *
     * @return The direction (world space, as authored).
     */
    vn::math::Vec3d direction() const;

    /** @brief Sets the light propagation direction (world space).
     *
     * @param direction Direction the light travels towards.
     */
    void setDirection(const vn::math::Vec3d& direction);

    /** @brief Returns whether the light has a position (point and spot lights).
     *
     * @return true for point and spot lights.
     */
    bool hasPosition() const;

    /** @brief Gets the light position (world space).
     *
     * @return The position; only meaningful for point and spot lights.
     */
    vn::math::Vec3d position() const;

    /** @brief Sets the light position (world space).
     *
     * @param position World-space position.
     */
    void setPosition(const vn::math::Vec3d& position);

    /** @brief Gets the range at which a positional light's contribution reaches zero.
     *
     * @return The range in world units, or 0 when the light has no cutoff.
     */
    float range() const;

    /** @brief Sets the range at which a positional light's contribution reaches zero.
     *
     * @details
     * - The shading falls off with distance and is exactly zero at the range, which is what lets a host bound
     *   the cost of a light instead of lighting the whole scene with it.
     * - 0 (or negative) means NO cutoff: the light follows an inverse-square falloff everywhere. A finite range
     *   is what a host normally wants, and the default a factory states.
     *
     * @param range Range in world units (<= 0 for no cutoff).
     */
    void setRange(float range);

    /** @brief Gets the spot cone's inner angle (degrees from the axis).
     *
     * @return The angle at which the cone is still at full strength.
     */
    double innerConeAngle() const;

    /** @brief Sets the spot cone's inner angle (degrees from the axis).
     *
     * @details
     * - The value must be finite and in `[0, outerConeAngle]`; an impossible value is refused and leaves the
     *   light unchanged, the same rule `Camera` and `Texture` state for their domains. When widening an existing
     *   cone, set the outer angle first so the pair stays valid.
     *
     * @param degrees Angle at which the cone is still at full strength (0..outerConeAngle).
     * @throws std::invalid_argument for a non-finite value, a negative value or one past the outer cone.
     */
    void setInnerConeAngle(double degrees);

    /** @brief Gets the spot cone's outer angle (degrees from the axis).
     *
     * @return The angle at which the cone has fallen to zero.
     */
    double outerConeAngle() const;

    /** @brief Sets the spot cone's outer angle (degrees from the axis).
     *
     * @details
     * - The value must be finite and in `[innerConeAngle, kMaxSpotConeDegrees]`; an impossible value is refused
     *   and leaves the light unchanged. A cone wider than `kMaxSpotShadowConeDegrees` is a valid LIGHT; it
     *   simply has no single perspective shadow map (see `BuiltinPipeline`).
     *
     * @param degrees Angle at which the cone has fallen to zero.
     * @throws std::invalid_argument for a non-finite value, one below the inner cone or one above 90 degrees.
     */
    void setOuterConeAngle(double degrees);

    /** @brief Returns whether the light casts a shadow (directional or spot).
     *
     * @return true when shadow casting is requested.
     */
    bool isCastingShadow() const;

    /** @brief Sets whether the light casts a shadow.
     *
     * @details
     * - Read by BuiltinPipeline::build, which builds ONE depth-only pass for the FIRST enabled, shadow-casting
     *   DIRECTIONAL or SPOT light of the content it was given (a directional light gets an orthographic light
     *   camera, a spot a perspective one taken from its cone; further casters, and content rendered by passes it
     *   did not create, stay unshadowed and are reported on the host's diagnostic channel).
     * - The picture decides whether it SHOWS shadows at all: with BuiltinPipelineDesc::shadows false no pass is built
     *   for any request, and nothing is reported - the request is left standing for the next picture that shows it.
     * - A POINT light has no pass yet (it needs six faces of one shadow - see backlog S6), so setting this on one
     *   has no effect and is reported.
     * - The engine itself schedules nothing: a shadow pass is an ordinary registered pass at
     *   PassStage::Depth.
     *
     * @param cast True to request shadow casting.
     */
    void setCastShadow(bool cast);

    /** @brief Gets the shadow-map settings (resolution / bias).
     *
     * @return The current settings.
     */
    const ShadowSettings& shadowSettings() const;

    /** @brief Sets the shadow-map settings.
     *
     * @param settings Shadow map configuration.
     */
    void setShadowSettings(const ShadowSettings& settings);

    /** @brief Sets the shadow-map resolution.
     *
     * @param resolution Shadow-map side length in texels.
     */
    void setShadowResolution(uint32_t resolution);

    /** @brief Sets the shadow depth bias.
     *
     * @param bias Depth bias (positive pushes the comparison away from self
     *             shadowing).
     */
    void setShadowBias(float bias);

    /** @brief Sets how much occlusion dims this light (see ShadowSettings::strength).
     *
     * @param strength 1 (the default) hides the light completely in shadow, 0 leaves the map without effect; values
     *                 between soften the shadow's darkness.
     */
    void setShadowStrength(float strength);

    /**
     * @brief Gets this light's numbers as one immutable value (see LightValue).
     *
     * @details
     * - THE SAME VALUE THE LIGHT STORES: the setters write one `LightValue`, and this returns a copy with the
     *   fields its kind does not use written zero and the shadow settings projected (`shadow_bias` / `shadow_strength`
     *   live in `shadow_settings_`). After it, a frame records from the value and never reads the object again.
     * - `id` is this light's handle, which is what a shadow map's `shadowOf` statement is matched against - the
     *   value is not dereferenced by its readers. `type` is the single answer to which payload fields are live.
     *
     * @return The light's fields as a value (a copy; no sharing, no lifetime).
     */
    LightValue value() const noexcept;
    /**
     * @brief Gets how many times this light's VALUES moved (see LightValue).
     *
     * @details
     * - A LIGHT ANNOUNCES NOTHING ON THE GRAPH: its setters write fields in place, so `Scene` cannot see an edit
     *   through the node epochs. This counter is the cheap key a cache needs (`Scene::lightSet` rebuilds the shared
     *   set only when one of its lights' revisions moved).
     * - `setName` does NOT bump it: the name is not part of the value a frame carries. Re-applying a value the light
     *   already holds is not an edit either (the setters compare first, as `Material`'s shading setters do).
     *
     * @return The revision (1 for a light that was never edited).
     */
    std::uint64_t revision() const noexcept;

  private:
    /// @brief The default authored light's values (the member initializer of `values_` copies this).
    ///
    /// @return The values a freshly constructed light holds: enabled, white, intensity 1, direction (0, 0, -1), cone
    ///         15 / 30 degrees.
    static LightValue defaultValue() noexcept;

  private:
    String         name_;
    /// The light's values in the frame's own shape: every field a setter writes lives here (its `id` included),
    /// except the shadow settings - those are kept in `shadow_settings_` and projected by `value()`. The two shadow
    /// fields this value type carries are overwritten by `value()` and are not read from this member.
    LightValue     values_{ defaultValue() };
    /// The shadow-map settings (`LightValue` carries the bias / strength the shading block reads; resolution is the
    /// map's own, for the builder that creates it).
    ShadowSettings shadow_settings_;
    /// How many times a setter that feeds `value()` ran (see revision()); `setName` does not count.
    std::uint64_t  revision_{ 1 };
};

VN_GRAPHICS_NS_END

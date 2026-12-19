#include <vine/graphics/Light.hpp>

#include <cmath>
#include <stdexcept>

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief Enforces the spot cone's one domain rule: finite angles with `0 <= inner <= outer <= 90`.
 *
 * @details
 * - ONE RULE FOR THE FACTORY AND BOTH SETTERS: a cone wider than a hemisphere is a point light with a direction, and a
 *   pair outside the domain is refused rather than silently clamped (the Camera / Texture rule). Keeping the pair
 *   valid in one place means neither setter has to remember the other's ceiling.
 *
 * @param inner Inner angle in degrees (full strength inside).
 * @param outer Outer angle in degrees (zero strength at and beyond).
 * @throws std::invalid_argument when either angle is non-finite or the pair violates `0 <= inner <= outer <= 90`.
 */
void requireSpotCone(const double inner, const double outer)
{
    if (!std::isfinite(inner) || !std::isfinite(outer) || inner < 0.0 || inner > outer || outer > kMaxSpotConeDegrees) {
        throw std::invalid_argument("Light: the spot cone angles must be finite and satisfy 0 <= inner <= outer <= 90");
    }
}

/**
 * @brief Stores @p value in @p field and moves @p revision only when the value differs.
 *
 * @details
 * - THE SAME RULE `Material` STATES for its shading values: a host that re-applies its light settings every frame
 *   must not make `Scene::lightSet` rebuild an identical set (see Light::revision).
 *
 * @param field    The stored value.
 * @param value    The value being stated.
 * @param revision The light's revision counter.
 */
template <typename T>
void assignIfChanged(T& field, const T& value, std::uint64_t& revision)
{
    if (field == value) {
        return;
    }
    field = value;
    ++revision;
}

} // namespace

LightValue Light::defaultValue() noexcept
{
    LightValue value;
    value.enabled            = true;
    value.type               = LightType::Ambient;
    value.color              = Colorf{ 1.0f, 1.0f, 1.0f, 1.0f };
    value.intensity          = 1.0f;
    value.direction          = vn::math::Vec3d{ 0.0, 0.0, -1.0 };
    value.position           = vn::math::Vec3d{ 0.0, 0.0, 0.0 };
    value.range              = 0.0f;
    value.inner_cone_degrees = 15.0;
    value.outer_cone_degrees = 30.0;
    value.cast_shadow        = false;
    return value;
}

Light::Light()
{
    values_.id = ContentRegistry::instance().allocate<LightTag>();
}

Light::~Light()
{
    // The id leaves with the object: a value or a shadow map that still names it afterwards reads "gone" instead of
    // resolving to whatever the slot holds next (see ContentId.hpp).
    ContentRegistry::instance().release(values_.id.handle());
}

LightId Light::id() const noexcept
{
    return values_.id;
}

String Light::name() const
{
    return name_;
}

void Light::setName(const String& name)
{
    name_ = name;
}

sptr<Light> Light::createAmbient()
{
    return vn::make_shared<Light>();
}

sptr<Light> Light::createDirectional(const vn::math::Vec3d& direction)
{
    auto light               = vn::make_shared<Light>();
    light->values_.type      = LightType::Directional;
    light->values_.direction = direction;
    return light;
}

sptr<Light> Light::createPoint(const vn::math::Vec3d& position, float range)
{
    auto light              = vn::make_shared<Light>();
    light->values_.type     = LightType::Point;
    light->values_.position = position;
    light->values_.range    = range;
    return light;
}

sptr<Light> Light::createSpot(const vn::math::Vec3d& position, const vn::math::Vec3d& direction, double inner_angle, double outer_angle, float range)
{
    requireSpotCone(inner_angle, outer_angle);
    auto light                        = vn::make_shared<Light>();
    light->values_.type               = LightType::Spot;
    light->values_.position           = position;
    light->values_.direction          = direction;
    light->values_.range              = range;
    light->values_.inner_cone_degrees = inner_angle;
    light->values_.outer_cone_degrees = outer_angle;
    return light;
}

LightType Light::type() const
{
    return values_.type;
}

bool Light::isEnabled() const
{
    return values_.enabled;
}

void Light::setEnabled(bool enabled)
{
    assignIfChanged(values_.enabled, enabled, revision_);
}

Colorf Light::color() const
{
    return values_.color;
}

void Light::setColor(const Colorf& color)
{
    assignIfChanged(values_.color, color, revision_);
}

float Light::intensity() const
{
    return values_.intensity;
}

void Light::setIntensity(float intensity)
{
    assignIfChanged(values_.intensity, intensity, revision_);
}

bool Light::hasDirection() const
{
    // A spot light is a directional light with a cone: both state a direction, and the packer writes it for
    // both (a point light's direction slot stays zero, which the shading reads as "no cone").
    return lightTypeHasDirection(values_.type);
}

vn::math::Vec3d Light::direction() const
{
    return values_.direction;
}

void Light::setDirection(const vn::math::Vec3d& direction)
{
    assignIfChanged(values_.direction, direction, revision_);
}

bool Light::hasPosition() const
{
    return lightTypeHasPosition(values_.type);
}

vn::math::Vec3d Light::position() const
{
    return values_.position;
}

void Light::setPosition(const vn::math::Vec3d& position)
{
    assignIfChanged(values_.position, position, revision_);
}

float Light::range() const
{
    return values_.range;
}

void Light::setRange(float range)
{
    assignIfChanged(values_.range, range, revision_);
}

double Light::innerConeAngle() const
{
    return values_.inner_cone_degrees;
}

void Light::setInnerConeAngle(double degrees)
{
    requireSpotCone(degrees, values_.outer_cone_degrees);
    assignIfChanged(values_.inner_cone_degrees, degrees, revision_);
}

double Light::outerConeAngle() const
{
    return values_.outer_cone_degrees;
}

void Light::setOuterConeAngle(double degrees)
{
    requireSpotCone(values_.inner_cone_degrees, degrees);
    assignIfChanged(values_.outer_cone_degrees, degrees, revision_);
}

bool Light::isCastingShadow() const
{
    return values_.cast_shadow;
}

void Light::setCastShadow(bool cast)
{
    assignIfChanged(values_.cast_shadow, cast, revision_);
}

const ShadowSettings& Light::shadowSettings() const
{
    return shadow_settings_;
}

void Light::setShadowSettings(const ShadowSettings& settings)
{
    if (shadow_settings_.resolution == settings.resolution && shadow_settings_.bias == settings.bias &&
        shadow_settings_.strength == settings.strength) {
        return;
    }
    shadow_settings_ = settings;
    ++revision_;
}

void Light::setShadowResolution(uint32_t resolution)
{
    assignIfChanged(shadow_settings_.resolution, resolution, revision_);
}

void Light::setShadowBias(float bias)
{
    assignIfChanged(shadow_settings_.bias, bias, revision_);
}

void Light::setShadowStrength(float strength)
{
    assignIfChanged(shadow_settings_.strength, strength, revision_);
}

std::uint64_t Light::revision() const noexcept
{
    return revision_;
}

LightValue Light::value() const noexcept
{
    // The stored value is already the frame's shape: only the fields the kind does not use are written zero in the
    // copy (a point light whose authored direction stays stored must not reach the shading block as a directional
    // one at the origin), and the two shadow fields are projected from the settings they live in.
    LightValue value      = values_;
    value.direction       = lightTypeHasDirection(values_.type) ? values_.direction : vn::math::Vec3d{};
    value.position        = lightTypeHasPosition(values_.type) ? values_.position : vn::math::Vec3d{};
    value.shadow_bias     = shadow_settings_.bias;
    value.shadow_strength = shadow_settings_.strength;
    return value;
}

VN_GRAPHICS_NS_END

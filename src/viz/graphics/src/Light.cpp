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

VN_OBJECT_META_IMPL(Light, vn::Object);

Light::Light()
{
    id_ = ContentRegistry::instance().allocate<LightTag>();
}

Light::~Light()
{
    // The id leaves with the object: a value or a shadow map that still names it afterwards reads "gone" instead of
    // resolving to whatever the slot holds next (see ContentId.hpp).
    ContentRegistry::instance().release(id_.handle());
}

LightId Light::id() const noexcept
{
    return id_;
}

String Light::name() const
{
    return name_;
}

void Light::setName(const String& name)
{
    name_ = name;
}

LightPtr Light::createAmbient()
{
    return vn::make_shared<Light>();
}

LightPtr Light::createDirectional(const vn::math::Vec3d& direction)
{
    auto light        = vn::make_shared<Light>();
    light->type_      = LightType::Directional;
    light->direction_ = direction;
    return light;
}

LightPtr Light::createPoint(const vn::math::Vec3d& position, float range)
{
    auto light       = vn::make_shared<Light>();
    light->type_     = LightType::Point;
    light->position_ = position;
    light->range_    = range;
    return light;
}

LightPtr Light::createSpot(const vn::math::Vec3d& position, const vn::math::Vec3d& direction, double inner_angle, double outer_angle, float range)
{
    requireSpotCone(inner_angle, outer_angle);
    auto light                 = vn::make_shared<Light>();
    light->type_               = LightType::Spot;
    light->position_           = position;
    light->direction_          = direction;
    light->range_              = range;
    light->inner_cone_degrees_ = inner_angle;
    light->outer_cone_degrees_ = outer_angle;
    return light;
}

LightType Light::type() const
{
    return type_;
}

bool Light::isEnabled() const
{
    return enabled_;
}

void Light::setEnabled(bool enabled)
{
    assignIfChanged(enabled_, enabled, revision_);
}

Colorf Light::color() const
{
    return color_;
}

void Light::setColor(const Colorf& color)
{
    assignIfChanged(color_, color, revision_);
}

float Light::intensity() const
{
    return intensity_;
}

void Light::setIntensity(float intensity)
{
    assignIfChanged(intensity_, intensity, revision_);
}

bool Light::hasDirection() const
{
    // A spot light is a directional light with a cone: both state a direction, and the packer writes it for
    // both (a point light's direction slot stays zero, which the shading reads as "no cone").
    return lightTypeHasDirection(type_);
}

vn::math::Vec3d Light::direction() const
{
    return direction_;
}

void Light::setDirection(const vn::math::Vec3d& direction)
{
    assignIfChanged(direction_, direction, revision_);
}

bool Light::hasPosition() const
{
    return lightTypeHasPosition(type_);
}

vn::math::Vec3d Light::position() const
{
    return position_;
}

void Light::setPosition(const vn::math::Vec3d& position)
{
    assignIfChanged(position_, position, revision_);
}

float Light::range() const
{
    return range_;
}

void Light::setRange(float range)
{
    assignIfChanged(range_, range, revision_);
}

double Light::innerConeAngle() const
{
    return inner_cone_degrees_;
}

void Light::setInnerConeAngle(double degrees)
{
    requireSpotCone(degrees, outer_cone_degrees_);
    assignIfChanged(inner_cone_degrees_, degrees, revision_);
}

double Light::outerConeAngle() const
{
    return outer_cone_degrees_;
}

void Light::setOuterConeAngle(double degrees)
{
    requireSpotCone(inner_cone_degrees_, degrees);
    assignIfChanged(outer_cone_degrees_, degrees, revision_);
}

bool Light::isCastingShadow() const
{
    return cast_shadow_;
}

void Light::setCastShadow(bool cast)
{
    assignIfChanged(cast_shadow_, cast, revision_);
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
    // Every field is written, the conditional ones included: a value that left a member at its default because
    // "this kind of light does not use it" would make a point light read as a directional one at the origin.
    LightValue value;
    value.id                 = id_;
    value.enabled            = enabled_;
    value.type               = type_;
    value.color              = color_;
    value.intensity          = intensity_;
    value.direction          = lightTypeHasDirection(type_) ? direction_ : vn::math::Vec3d{};
    value.position           = lightTypeHasPosition(type_) ? position_ : vn::math::Vec3d{};
    value.range              = range_;
    value.inner_cone_degrees = inner_cone_degrees_;
    value.outer_cone_degrees = outer_cone_degrees_;
    value.cast_shadow        = cast_shadow_;
    value.shadow_bias        = shadow_settings_.bias;
    value.shadow_strength    = shadow_settings_.strength;
    return value;
}

VN_GRAPHICS_NS_END

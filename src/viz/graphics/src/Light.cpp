#include <vine/graphics/Light.hpp>

#include <algorithm>

VN_GRAPHICS_NS_BEGIN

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
    return make_intrusive<Light>();
}

LightPtr Light::createDirectional(const vn::math::Vec3d& direction)
{
    auto light        = make_intrusive<Light>();
    light->type_      = LightType::Directional;
    light->direction_ = direction;
    return light;
}

LightPtr Light::createPoint(const vn::math::Vec3d& position, float range)
{
    auto light       = make_intrusive<Light>();
    light->type_     = LightType::Point;
    light->position_ = position;
    light->range_    = range;
    return light;
}

LightPtr Light::createSpot(const vn::math::Vec3d& position, const vn::math::Vec3d& direction, double inner_angle, double outer_angle, float range)
{
    auto light        = make_intrusive<Light>();
    light->type_      = LightType::Spot;
    light->position_  = position;
    light->direction_ = direction;
    light->range_     = range;
    // OUTER first: the inner setter clamps against the outer one, so this order keeps the caller's intent
    // when the two arrive the other way round (see setInnerConeAngle).
    light->setOuterConeAngle(outer_angle);
    light->setInnerConeAngle(inner_angle);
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
    enabled_ = enabled;
    ++revision_;
}

Colorf Light::color() const
{
    return color_;
}

void Light::setColor(const Colorf& color)
{
    color_ = color;
    ++revision_;
}

float Light::intensity() const
{
    return intensity_;
}

void Light::setIntensity(float intensity)
{
    intensity_ = intensity;
    ++revision_;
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
    direction_ = direction;
    ++revision_;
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
    position_ = position;
    ++revision_;
}

float Light::range() const
{
    return range_;
}

void Light::setRange(float range)
{
    range_ = range;
    ++revision_;
}

double Light::innerConeAngle() const
{
    return inner_cone_degrees_;
}

void Light::setInnerConeAngle(double degrees)
{
    // Clamped against the OUTER angle, so the pair always describes a cone with a non-negative soft edge: a
    // caller that states them in the other order still gets a usable light (see setOuterConeAngle).
    inner_cone_degrees_ = std::clamp(degrees, 0.0, kMaxSpotConeDegrees);
    if (inner_cone_degrees_ > outer_cone_degrees_) {
        inner_cone_degrees_ = outer_cone_degrees_;
    }
    ++revision_;
}

double Light::outerConeAngle() const
{
    return outer_cone_degrees_;
}

void Light::setOuterConeAngle(double degrees)
{
    // THE LIGHT'S CEILING IS THE SHADOW CAMERA'S (see kMaxSpotConeDegrees): one constant, so a cone that lights is a
    // cone `spotShadowMatrix` covers.
    outer_cone_degrees_ = std::clamp(degrees, 0.0, kMaxSpotConeDegrees);
    if (outer_cone_degrees_ < inner_cone_degrees_) {
        inner_cone_degrees_ = outer_cone_degrees_;
    }
    ++revision_;
}

bool Light::isCastingShadow() const
{
    return cast_shadow_;
}

void Light::setCastShadow(bool cast)
{
    cast_shadow_ = cast;
    ++revision_;
}

const ShadowSettings& Light::shadowSettings() const
{
    return shadow_settings_;
}

void Light::setShadowSettings(const ShadowSettings& settings)
{
    shadow_settings_ = settings;
    ++revision_;
}

void Light::setShadowResolution(uint32_t resolution)
{
    shadow_settings_.resolution = resolution;
    ++revision_;
}

void Light::setShadowBias(float bias)
{
    shadow_settings_.bias = bias;
    ++revision_;
}

void Light::setShadowStrength(float strength)
{
    shadow_settings_.strength = strength;
    ++revision_;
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

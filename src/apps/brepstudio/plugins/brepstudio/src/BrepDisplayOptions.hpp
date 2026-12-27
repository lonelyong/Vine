#pragma once

#include <cmath>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/ConfigCategory.hpp>
#include <vine/appfw/ConfigGroup.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/math/Math.hpp>

namespace brepstudio
{

/// ConfigManager key of the linear deflection a B-rep open meshes faces with, in model units.
inline constexpr const char8_t* kDisplayDeflectionKey = u8"brepstudio.display.deflection";

/// ConfigManager key of the angular deflection a B-rep open meshes faces with, in radians.
inline constexpr const char8_t* kDisplayAngleKey = u8"brepstudio.display.angle";

/// Lowest display precision the settings editor and the read parameters accept.
inline constexpr double kMinimumDisplayPrecision = 1.0e-6;

/// Highest linear display deflection, in model units.
inline constexpr double kMaximumDisplayDeflection = 1.0e6;

/// Highest angular display deflection, in radians: a half turn.
inline constexpr double kMaximumDisplayAngle = vn::math::PI;

/**
 * @brief The B-rep display options BrepStudio uses when no configured value is available.
 *
 * @details
 * - Faces and edges are both requested: BrepStudio displays the solid's edges beside its faces and uses the same
 *   generic projection entries for picking and editing. The deflection and angle are `brep::TessellationOptions`'
 *   defaults; the product configuration may override them per open.
 *
 * @return The default display options with edges enabled.
 */
inline vn::brep::TessellationOptions brepDisplayOptions()
{
    vn::brep::TessellationOptions options;
    options.edges = true;
    return options;
}

/**
 * @brief Reports whether one configured or supplied display precision value lies in the product domain.
 *
 * @param value     Candidate value.
 * @param maximum   Inclusive upper bound (deflection or angle).
 * @return true when the value is finite and within `[kMinimumDisplayPrecision, maximum]`.
 */
inline bool isValidDisplayPrecision(const double value, const double maximum) noexcept
{
    return std::isfinite(value) && value >= kMinimumDisplayPrecision && value <= maximum;
}

/**
 * @brief Registers BrepStudio's display precision configuration items.
 *
 * @details
 * - The two items are the product's display configuration: their defaults seed the per-open read-parameter dialog and
 *   non-interactive opens when the stored value is valid. They live under the product's category/group, ordered after
 *   the framework's standard tabs, because they name a product capability rather than a host-wide preference.
 * - Idempotent: an item already registered under the same key counts as present; a key owned by another tree node is
 *   reported by the bool result rather than overwritten.
 *
 * @param registry Registry that receives the category, group and items.
 * @return true when both items are present after the call; false when a key is held by another owner.
 */
inline bool registerBrepDisplayConfig(vn::appfw::ConfigRegistry& registry)
{
    vn::appfw::ConfigCategory* category = registry.ensureCategory(u8"brepstudio");
    category->label(vn::appfw::translate("brepstudio", "BRep Studio"));
    category->description(vn::appfw::translate("brepstudio", "BRep Studio settings"));
    category->order(100);

    vn::appfw::ConfigGroup* group = category->ensureGroup(u8"display");
    group->label(vn::appfw::translate("brepstudio", "Display"));
    group->description(vn::appfw::translate("brepstudio", "Tessellation precision used when a B-rep model is opened"));

    const vn::brep::TessellationOptions defaults;

    vn::appfw::ConfigItem deflection(kDisplayDeflectionKey,
                                     vn::appfw::translate("brepstudio", "Linear deflection"),
                                     vn::appfw::ConfigItemType::Double);
    deflection
      .description(vn::appfw::translate("brepstudio",
                                        "Maximum distance between a curved face and its triangles, in model units"))
      .defaultValue(defaults.deflection)
      .range(kMinimumDisplayPrecision, kMaximumDisplayDeflection)
      .step(0.01);

    vn::appfw::ConfigItem angle(kDisplayAngleKey, vn::appfw::translate("brepstudio", "Angular deflection"),
                                vn::appfw::ConfigItemType::Double);
    angle
      .description(vn::appfw::translate("brepstudio",
                                        "Maximum angle between the normals of adjacent triangles, in radians"))
      .defaultValue(defaults.angle)
      .range(kMinimumDisplayPrecision, kMaximumDisplayAngle)
      .step(0.05);

    const bool deflection_added = group->addItem(deflection);
    const bool angle_added      = group->addItem(angle);
    return (deflection_added || group->item(vn::String(kDisplayDeflectionKey)) != nullptr) &&
           (angle_added || group->item(vn::String(kDisplayAngleKey)) != nullptr);
}

/**
 * @brief Reads the configured display precision, falling back to the tessellation defaults for absent/invalid values.
 *
 * @details
 * - A hand-edited configuration file must leave opening working: a value outside the valid domain (not finite, below
 *   the minimum or above the maximum) falls back to `brep::TessellationOptions`' default independently for each key.
 *
 * @param config Configuration manager; null answers the tessellation defaults.
 * @return `{ deflection, angle }` in model units and radians.
 */
inline std::pair<double, double> brepDisplayPrecision(const vn::appfw::ConfigManager* config)
{
    const vn::brep::TessellationOptions defaults;
    double                              deflection = defaults.deflection;
    double                              angle      = defaults.angle;
    if (config != nullptr) {
        const double stored_deflection =
          config->getDouble(vn::String(kDisplayDeflectionKey), defaults.deflection);
        if (isValidDisplayPrecision(stored_deflection, kMaximumDisplayDeflection)) {
            deflection = stored_deflection;
        }
        const double stored_angle = config->getDouble(vn::String(kDisplayAngleKey), defaults.angle);
        if (isValidDisplayPrecision(stored_angle, kMaximumDisplayAngle)) {
            angle = stored_angle;
        }
    }
    return { deflection, angle };
}

/**
 * @brief Returns the display tessellation options for the given configuration snapshot.
 *
 * @param config Configuration manager; null answers the tessellation defaults.
 * @return Options with the configured (validated) precision and edges enabled.
 */
inline vn::brep::TessellationOptions brepDisplayOptions(const vn::appfw::ConfigManager* config)
{
    vn::brep::TessellationOptions options = brepDisplayOptions();
    const auto [deflection, angle]        = brepDisplayPrecision(config);
    options.deflection                    = deflection;
    options.angle                         = angle;
    return options;
}

/**
 * @brief Declares the per-open read parameters the B-rep formats accept.
 *
 * @details
 * - The declaration is fixed registration data: `deflection` and `angle` are optional `Double` parameters with the
 *   product's static defaults and inclusive precision constraints. Its labels and descriptions are product text.
 *
 * @return The single default parameter set handed to each `brep` format registration.
 */
inline vn::appfw::CommandParameterSet brepReadParameters()
{
    using vn::appfw::CommandNumberBound;
    using vn::appfw::CommandNumberInterval;
    using vn::appfw::CommandParameter;
    using vn::appfw::CommandParameterKind;
    using vn::appfw::CommandParameterSet;
    using vn::appfw::CommandValue;

    const vn::brep::TessellationOptions defaults;

    CommandParameter deflection;
    deflection.name          = u8"deflection";
    deflection.kind          = CommandParameterKind::Double;
    deflection.label         = vn::appfw::translate("brepstudio", "Linear deflection");
    deflection.description   = vn::appfw::translate(
      "brepstudio", "Maximum distance between a curved face and its triangles, in model units");
    deflection.default_value = CommandValue(defaults.deflection);
    deflection.constraint    = CommandNumberInterval{ CommandNumberBound{ kMinimumDisplayPrecision, false },
                                                      CommandNumberBound{ kMaximumDisplayDeflection, false } };

    CommandParameter angle;
    angle.name          = u8"angle";
    angle.kind          = CommandParameterKind::Double;
    angle.label         = vn::appfw::translate("brepstudio", "Angular deflection");
    angle.description   = vn::appfw::translate(
      "brepstudio", "Maximum angle between the normals of adjacent triangles, in radians");
    angle.default_value = CommandValue(defaults.angle);
    angle.constraint    = CommandNumberInterval{ CommandNumberBound{ kMinimumDisplayPrecision, false },
                                                 CommandNumberBound{ kMaximumDisplayAngle, false } };

    CommandParameterSet set;
    set.is_default  = true;
    set.description = vn::appfw::translate("brepstudio", "Tessellation precision for the opened B-rep document");
    set.parameters  = { deflection, angle };
    return set;
}

/**
 * @brief Builds the runtime read defaults from BrepStudio's display configuration.
 *
 * @param config Configuration manager; null answers the tessellation defaults.
 * @return Typed `deflection` / `angle` values for the format `read_defaults` provider.
 */
inline vn::appfw::CommandArguments brepReadDefaults(const vn::appfw::ConfigManager* config)
{
    const auto [deflection, angle] = brepDisplayPrecision(config);
    return vn::appfw::CommandArguments::fromValues({
      { vn::String(u8"deflection"), vn::appfw::CommandValue(deflection) },
      { vn::String(u8"angle"), vn::appfw::CommandValue(angle) },
    });
}

/**
 * @brief Supplies canonical read values for a document's already-chosen display options (reload path).
 *
 * @param options Tessellation options stored by the document.
 * @return Typed `deflection` / `angle` values for the format read-parameter resolver.
 */
inline vn::appfw::CommandArguments brepReadArguments(const vn::brep::TessellationOptions& options)
{
    return vn::appfw::CommandArguments::fromValues({
      { vn::String(u8"deflection"), vn::appfw::CommandValue(options.deflection) },
      { vn::String(u8"angle"), vn::appfw::CommandValue(options.angle) },
    });
}

/**
 * @brief Converts canonical read values into the display tessellation options for one open/read.
 *
 * @details
 * - The read callback consumes these validated values only and never consults configuration; edges are always enabled
 *   for BrepStudio's display.
 *
 * @param values Canonical read values from `DocumentManager::resolveReadValues()`.
 * @return Tessellation options with the resolved deflection/angle and edges enabled.
 */
inline vn::brep::TessellationOptions brepTessellationOptions(const vn::appfw::CommandArguments& values)
{
    vn::brep::TessellationOptions options = brepDisplayOptions();
    if (const auto deflection = values.value<double>(u8"deflection"); deflection.has_value()) {
        options.deflection = *deflection;
    }
    if (const auto angle = values.value<double>(u8"angle"); angle.has_value()) {
        options.angle = *angle;
    }
    return options;
}

} // namespace brepstudio

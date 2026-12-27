#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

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
 * @brief One display-precision setting shared by the configuration registry and the format read parameters.
 *
 * @details
 * - One record owns the product vocabulary for one precision: configuration key, read-parameter name, label,
 *   description, default, inclusive range, settings step and the `TessellationOptions` field it stores into. The
 *   settings items, the open dialog declaration and the option conversion all read this one table, so defaults,
 *   labels and ranges cannot drift between surfaces (`G1`, `G4`, `G6`).
 */
struct DisplayPrecisionField {
    const char8_t* config_key;    ///< ConfigManager path.
    const char8_t* read_name;     ///< Read-parameter name used by the format declaration and its values.
    vn::String     label;         ///< Settings item and dialog label.
    vn::String     description;   ///< Settings item and dialog description.
    double         default_value; ///< Product default.
    double         minimum;       ///< Inclusive lower bound.
    double         maximum;       ///< Inclusive upper bound.
    double         step;          ///< Settings editor step.
    double vn::brep::TessellationOptions::* option; ///< Target field in the projection options.
};

/**
 * @brief The product's display-precision fields in dialog/settings order.
 *
 * @return Deflection then angle, translated for the current language.
 */
inline std::array<DisplayPrecisionField, 2> displayPrecisionFields()
{
    const vn::brep::TessellationOptions defaults;

    DisplayPrecisionField deflection;
    deflection.config_key    = kDisplayDeflectionKey;
    deflection.read_name     = u8"deflection";
    deflection.label         = vn::appfw::translate("brepstudio", "Linear deflection");
    deflection.description   = vn::appfw::translate(
      "brepstudio", "Maximum distance between a curved face and its triangles, in model units");
    deflection.default_value = defaults.deflection;
    deflection.minimum       = kMinimumDisplayPrecision;
    deflection.maximum       = kMaximumDisplayDeflection;
    deflection.step          = 0.01;
    deflection.option        = &vn::brep::TessellationOptions::deflection;

    DisplayPrecisionField angle;
    angle.config_key    = kDisplayAngleKey;
    angle.read_name     = u8"angle";
    angle.label         = vn::appfw::translate("brepstudio", "Angular deflection");
    angle.description   = vn::appfw::translate(
      "brepstudio", "Maximum angle between the normals of adjacent triangles, in radians");
    angle.default_value = defaults.angle;
    angle.minimum       = kMinimumDisplayPrecision;
    angle.maximum       = kMaximumDisplayAngle;
    angle.step          = 0.05;
    angle.option        = &vn::brep::TessellationOptions::angle;

    return { deflection, angle };
}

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
 * @brief Returns the display tessellation options for one configuration snapshot.
 *
 * @details
 * - Each configured precision is validated against its declared inclusive range; an absent, non-finite or
 *   out-of-range stored value falls back to that field's default independently, so hand-edited configuration cannot
 *   break opening.
 *
 * @param config Configuration manager; null answers the default options.
 * @return Options with the validated precision and edges enabled.
 */
inline vn::brep::TessellationOptions brepDisplayOptions(const vn::appfw::ConfigManager* config)
{
    vn::brep::TessellationOptions options = brepDisplayOptions();
    if (config == nullptr) {
        return options;
    }
    for (const DisplayPrecisionField& field : displayPrecisionFields()) {
        const double stored = config->getDouble(vn::String(field.config_key), field.default_value);
        options.*(field.option) =
          std::isfinite(stored) && stored >= field.minimum && stored <= field.maximum ? stored : field.default_value;
    }
    return options;
}

/**
 * @brief Registers BrepStudio's display precision configuration items.
 *
 * @details
 * - The items are built from `displayPrecisionFields()`: their defaults seed the per-open read-parameter dialog and
 *   non-interactive opens when the stored value is valid. They live under the product's category/group, ordered after
 *   the framework's standard tabs, because they name a product capability rather than a host-wide preference.
 * - Idempotent: an item already registered under the same key counts as present; a key owned by another tree node is
 *   reported by the bool result rather than overwritten.
 *
 * @param registry Registry that receives the category, group and items.
 * @return true when every item is present after the call; false when a key is held by another owner.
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

    bool all_present = true;
    for (const DisplayPrecisionField& field : displayPrecisionFields()) {
        vn::appfw::ConfigItem item(field.config_key, field.label, vn::appfw::ConfigItemType::Double);
        item.description(field.description)
          .defaultValue(field.default_value)
          .range(field.minimum, field.maximum)
          .step(field.step);
        const bool added = group->addItem(item);
        all_present      = all_present && (added || group->item(vn::String(field.config_key)) != nullptr);
    }
    return all_present;
}

/**
 * @brief Declares the per-open read parameters the B-rep formats accept.
 *
 * @details
 * - The declaration is fixed registration data built from `displayPrecisionFields()`: optional `Double` parameters
 *   with the product's static defaults, inclusive precision constraints and product labels.
 *
 * @return The single default parameter set handed to each `brep` format registration.
 */
inline vn::appfw::CommandParameterSet brepReadParameters()
{
    vn::appfw::CommandParameterSet set;
    set.is_default  = true;
    set.description = vn::appfw::translate("brepstudio", "Tessellation precision for the opened B-rep document");
    for (const DisplayPrecisionField& field : displayPrecisionFields()) {
        vn::appfw::CommandParameter parameter;
        parameter.name          = field.read_name;
        parameter.kind          = vn::appfw::CommandParameterKind::Double;
        parameter.label         = field.label;
        parameter.description   = field.description;
        parameter.default_value = vn::appfw::CommandValue(field.default_value);
        parameter.constraint    = vn::appfw::CommandNumberInterval{
            vn::appfw::CommandNumberBound{ field.minimum, false },
            vn::appfw::CommandNumberBound{ field.maximum, false },
        };
        set.parameters.push_back(std::move(parameter));
    }
    return set;
}

/**
 * @brief Builds typed read values from one set of tessellation options.
 *
 * @param options Projection options whose precision is carried as read values.
 * @return Typed `deflection` / `angle` values for a format read or a reloader.
 */
inline vn::appfw::CommandArguments brepReadValues(const vn::brep::TessellationOptions& options)
{
    std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
    for (const DisplayPrecisionField& field : displayPrecisionFields()) {
        values.emplace_back(vn::String(field.read_name), vn::appfw::CommandValue(options.*(field.option)));
    }
    return vn::appfw::CommandArguments::fromValues(std::move(values));
}

/**
 * @brief Builds the runtime read defaults from BrepStudio's display configuration.
 *
 * @param config Configuration manager; null answers the default options.
 * @return Typed `deflection` / `angle` values for the format `read_defaults` provider.
 */
inline vn::appfw::CommandArguments brepReadDefaults(const vn::appfw::ConfigManager* config)
{
    return brepReadValues(brepDisplayOptions(config));
}

/**
 * @brief Converts canonical read values into the display tessellation options for one open/read.
 *
 * @details
 * - The read callback consumes these validated values only and never consults configuration; edges are always
 *   enabled for BrepStudio's display.
 *
 * @param values Canonical read values from `DocumentManager::resolveReadValues()`.
 * @return Tessellation options with the resolved deflection/angle and edges enabled.
 */
inline vn::brep::TessellationOptions brepTessellationOptions(const vn::appfw::CommandArguments& values)
{
    vn::brep::TessellationOptions options = brepDisplayOptions();
    for (const DisplayPrecisionField& field : displayPrecisionFields()) {
        if (const std::optional<double> value = values.value<double>(field.read_name)) {
            options.*(field.option) = *value;
        }
    }
    return options;
}

} // namespace brepstudio

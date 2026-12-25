#pragma once

#include <cmath>
#include <memory>
#include <utility>

#include <meshstudio/kit/ModelDocumentPayload.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ConfigCategory.hpp>
#include <vine/appfw/ConfigGroup.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/logging/Log.hpp>
#include <vine/math/Math.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "ModelDocument.hpp"
#include "ModelRead.hpp"

namespace meshstudio
{

/// ConfigManager key of the linear deflection a STEP open meshes its faces with, in model units.
inline constexpr const char8_t* kStepDeflectionKey = u8"meshstudio.step.deflection";

/// ConfigManager key of the angular deflection a STEP open meshes its faces with, in radians.
inline constexpr const char8_t* kStepAngleKey = u8"meshstudio.step.angle";

/// Lowest precision the settings editor accepts: the finest unit its six-decimal display can show.
inline constexpr double kMinimumStepPrecision = 1.0e-6;

/// Highest linear deflection the settings editor accepts, in model units.
inline constexpr double kMaximumStepDeflection = 1.0e6;

/// Highest angular deflection the settings editor accepts, in radians: a half turn.
inline constexpr double kMaximumStepAngle = vn::math::PI;

/**
 * @brief Registers Mesh Studio's STEP precision settings in the configuration registry.
 *
 * @details
 * - The two items are the ones `stepTessellationOptions()` reads: the user states the precision in the Settings
 *   window before opening a STEP model (`meshstudio.md` 2.21).
 * - They live under the product's own `Mesh Studio` tab and `STEP` group, ordered after the framework's standard
 *   tabs, because they name a product capability rather than a host-wide preference.
 * - Idempotent: an item already registered under the same key (a second load) counts as registered; the key is the
 *   product's own name, so a collision with another owner is a real conflict rather than something to overwrite.
 *
 * @param registry Registry that receives the category, group and items.
 * @return true when both items are present after the call; false when a key is held by another owner.
 */
inline bool registerStepPrecision(vn::appfw::ConfigRegistry& registry)
{
    vn::appfw::ConfigCategory* category = registry.ensureCategory(u8"meshstudio");
    category->label(vn::appfw::translate("meshstudio", "Mesh Studio"));
    category->description(vn::appfw::translate("meshstudio", "Mesh Studio settings"));
    category->order(100); // after the framework's standard tabs, which are ordered 0..6

    vn::appfw::ConfigGroup* group = category->ensureGroup(u8"step");
    group->label(vn::appfw::translate("meshstudio", "STEP"));
    group->description(vn::appfw::translate("meshstudio", "Tessellation precision used before a STEP model is opened"));

    const vn::brep::TessellationOptions defaults;

    vn::appfw::ConfigItem deflection(kStepDeflectionKey, vn::appfw::translate("meshstudio", "Linear deflection"),
                                     vn::appfw::ConfigItemType::Double);
    deflection
        .description(vn::appfw::translate("meshstudio", "Maximum distance between a curved face and its triangles, in model units"))
        .defaultValue(defaults.deflection)
        .range(kMinimumStepPrecision, kMaximumStepDeflection)
        .step(0.01);

    vn::appfw::ConfigItem angle(kStepAngleKey, vn::appfw::translate("meshstudio", "Angular deflection"),
                                vn::appfw::ConfigItemType::Double);
    angle.description(vn::appfw::translate("meshstudio", "Maximum angle between the normals of adjacent triangles, in radians"))
         .defaultValue(defaults.angle)
         .range(kMinimumStepPrecision, kMaximumStepAngle)
         .step(0.05);

    const bool deflection_added = group->addItem(deflection);
    const bool angle_added      = group->addItem(angle);
    return (deflection_added || group->item(vn::String(kStepDeflectionKey)) != nullptr) &&
           (angle_added || group->item(vn::String(kStepAngleKey)) != nullptr);
}

/**
 * @brief Reads the precision a STEP open meshes its faces with.
 *
 * @details
 * - The values are read when the open starts, so a change in the Settings window reaches the next open and a reload
 *   without a second channel between the window and the reader (the configuration is the one state).
 * - A stored value outside the domain (not finite, or zero / negative, or an angle past a half turn) falls back to
 *   the brep default, the rule an unknown configured choice follows elsewhere: a hand-edited configuration file must
 *   leave the next open working. The editor's declared range keeps ordinary edits inside the domain.
 *
 * @param config Configuration holding the two keys; null answers the brep defaults.
 * @return The tessellation precision, normal production (normals on - the viewer reads location 1) and edge output
 *         (Mesh Studio displays and selects B-rep faces and edges).
 */
inline vn::brep::TessellationOptions stepTessellationOptions(const vn::appfw::ConfigManager* config)
{
    vn::brep::TessellationOptions options;
    options.edges = true; // the product shows the solid's edges beside its faces
    if (config == nullptr) {
        return options;
    }

    const double deflection = config->getDouble(vn::String(kStepDeflectionKey), options.deflection);
    if (std::isfinite(deflection) && deflection > 0.0) {
        options.deflection = deflection;
    }
    const double angle = config->getDouble(vn::String(kStepAngleKey), options.angle);
    if (std::isfinite(angle) && angle > 0.0 && angle <= kMaximumStepAngle) {
        options.angle = angle;
    }
    return options;
}

/**
 * @brief The `step` format registration for the `model` type: opens a STEP file as a tessellated mesh model.
 *
 * @details
 * - The format half of "Mesh Studio opens STEP files": the type's readable format table maps the `stp` and `step`
 *   suffixes to this reader, so the shell's open flow, the Open page filters, the Recent page and `reload_document`
 *   reach it without a product command (`meshstudio.md` 2.21).
 * - The reader runs `readModelFile()` with `stepTessellationOptions(config)`: the configured precision is read when
 *   the open starts, so the values set in the Settings window before the open apply. The payload carries the paired
 *   chunked model and topology map - the BrepShape the loader built is released inside `kit::loadModel()`.
 * - Readable only: a mesh model cannot be written back to a B-rep, so no `write` callback is registered.
 *
 * @param config Configuration holding the precision keys; null uses the brep defaults. Borrowed; it must outlive
 *               the registration's reader.
 * @return The registration to hand to `DocumentManager::registerFormat()`.
 */
inline vn::appfw::DocumentFormatRegistration stepFormatRegistration(const vn::appfw::ConfigManager* config)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = ModelDocument::kTypeId;
    format.name       = vn::String(u8"step");
    format.extensions = { vn::String(u8"stp"), vn::String(u8"step") };
    format.read       = [config](const vn::appfw::DocumentSource& source, vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
        if (!vn::appfw::isFileSource(source)) {
            VN_LOGW("meshstudio: the step format reads file: sources only");
            return nullptr;
        }

        ModelFileReadResult read = readModelFile(vn::appfw::fileSourcePath(source), stepTessellationOptions(config), std::move(progress));
        if (read.model == nullptr) {
            VN_LOGW("meshstudio: {}", read.reason.as_std_str());
            return nullptr;
        }

        auto payload          = std::make_unique<meshstudio::kit::ModelDocumentPayload>();
        payload->display_name = std::move(read.display_name);
        payload->model        = std::move(read.model);
        payload->topology_map = std::move(read.topology_map);
        return payload;
    };
    return format;
}

} // namespace meshstudio

#pragma once

#include <array>

#include <vine/appfw/DocumentManager.hpp>

#include "DeviceDocument.hpp"
#include "WorkcellDocument.hpp"

namespace robotstudio
{

/**
 * @brief The document types this product registers: one list every all-types surface reads.
 *
 * @details
 * - THE SET OF ROBOT DOCUMENTS IS ONE FACT (`G1`): the view is registered for every type in it, and `reload_document`
 *   declares that it acts on every one. Before the list existed, a third type meant editing each of those surfaces,
 *   which is the shape that lets one of them silently forget the new type (`G9`).
 * - The entries are the classes' own `kTypeId`, not a second spelling: a renamed type moves in one place.
 * - Type REGISTRATION stays explicit in `installRobotStudioDocumentTypes()`, because each type states its own display
 *   name, creation declaration and factory; only "which types exist" is shared here.
 */
inline constexpr std::array<const char8_t*, 2> kRoboticsDocumentTypeIds = {
    DeviceDocument::kTypeId,
    WorkcellDocument::kTypeId,
};

/**
 * @brief Registers the product's two document types, each with the creation choice its factory reads.
 *
 * @details
 * - DEVICE AND SCENE ARE DIFFERENT DOCUMENTS (`2.2`): a `device` is one device DEFINITION, the object a scene is
 *   later assembled from, and a `scene` is one workcell of instances. This function is the one place that states
 *   what each type is called, what a new one may be told, and how it is made.
 * - The device's creation declares the KIND (`detail::deviceCreationParameters()`), read from the kit's catalogue,
 *   so the shell's `create_document type=device`, the product's `create_device` and a script are one request checked
 *   by one rule (`2.23`).
 * - The scene's creation declares nothing: a scene starts empty and grows through its own edits (`2.24`).
 * - A host that loads the plugin gets this from `load()`; a suite calls the same function, so the two cannot drift.
 *
 * @param documents The manager whose types are registered; must outlive the plugin's load.
 */
void installRobotStudioDocumentTypes(vn::appfw::DocumentManager& documents);

/**
 * @brief Registers the openers that build the product's documents from a file or a loaded payload.
 *
 * @details
 * - A payload names WHAT is being opened (a file, a loaded measurement) and the opener names the TYPE it builds, so
 *   the manager owns the open set while the product owns its formats (`appfw-document-model.md` F3).
 *
 * @param documents The manager whose openers are registered; its types are registered first.
 */
void installRobotStudioOpeners(vn::appfw::DocumentManager& documents);

} // namespace robotstudio

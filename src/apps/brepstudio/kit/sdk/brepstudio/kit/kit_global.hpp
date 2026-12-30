#pragma once

#include <vine/vn_global.hpp>

// The kit's export macro: a Windows build marks every symbol the content plugin and suites import. The macro's head
// is the product's package namespace (`brepstudio`), so two products may each own a Kit without colliding.
#ifdef BREPSTUDIO_KIT_LIB
#    define BREPSTUDIO_KIT_API VN_EXPORT
#else
#    define BREPSTUDIO_KIT_API VN_IMPORT
#endif

/**
 * @brief The kit's ABI revision: a consumer compiled against a different one must be rebuilt.
 *
 * @details
 * - Bumped by a change a compiler cannot absorb from the header alone: a signature, a struct layout or an enum
 *   width. Adding a function does not bump it.
 * - Revision 1u is the initial skeleton: the B-rep file read result and the `brep` document payload.
 * - Revision 2u addresses source definitions by stable `PartId`/`BodyId` instead of dense indices.
 * - Revision 3u adds the projection tessellation options to `BrepDocumentPayload` so a document keeps the precision
 *   chosen at open through edit re-projection and reload.
 * - Revision 4u adds `material_mode` (`MeshExportMaterialMode`) to `MeshExportOptions` and `ConvertOptions` so
 *   mesh export chooses one material for the whole model or one derived material per exported part.
 */
#define BREPSTUDIO_KIT_ABI_VERSION 4u

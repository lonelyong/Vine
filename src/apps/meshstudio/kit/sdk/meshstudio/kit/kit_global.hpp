#pragma once

#include <vine/vn_global.hpp>

// The kit's export macro: a Windows build must mark every symbol the content plugin, a front end or a suite
// imports from this library, and on the other platforms both branches expand to nothing.
// MESHSTUDIO_KIT_LIB is stated by that library's own CMake target and by nothing else; the macro's head is the
// owner's (`meshstudio`, the product's namespace), so two products may each own a `Kit` without colliding.
#ifdef MESHSTUDIO_KIT_LIB
#    define MESHSTUDIO_KIT_API VN_EXPORT
#else
#    define MESHSTUDIO_KIT_API VN_IMPORT
#endif

/**
 * @brief The kit's ABI revision: a plugin compiled against a different one must be rebuilt.
 *
 * @details
 * - Bumped by a change a compiler cannot absorb from the header alone: a signature, a struct's layout
 *   (`OperationResult`, `SimplifyOptions`, `GenerateNormalsOptions`, `MeshFileOptions`, `ModelBounds`,
 *   `TriangleRef`, `MergeOptions`, `MergeResult`) or an enum's width (`MergeScope`, whose `std::uint8_t` is part of
 *   the layout). Adding a function or a class does not bump it: an old plugin never calls one it does not know.
 * - `Operation`'s vtable is a contract too, because a consumer may derive from it: a virtual added to that class
 *   goes at the END, and a change to the existing order bumps this number. Revision 2 replaced `apply(Model&)` with
 *   `apply(Model&, const OperationContext&)`; revision 3 replaced that context with the standard
 *   `vn::progress::ProgressRange`; revision 4 briefly returned a paired B-rep tessellation result from `loadModel()`;
 *   revision 5 removed MeshStudio's B-rep path, so `loadModel()` returns the mesh model alone and
 *   `MeshDocumentPayload` carries no topology-map sidecar; revision 6 drops the hollow `implemented` result flag,
 *   makes every in-place operation's cancellation atomic and renames `NormalsOptions` to `GenerateNormalsOptions`;
 *   revision 7 replaces `ConvertOptions` with the common `MeshFileOptions` and adds the standalone
 *   `simplifyFile()` / `generateNormalsFile()` file actions, keeping `convert()` format conversion only;
 *   revision 8 adds the shading/crease-angle/weighting choices to `GenerateNormalsOptions`, the boundary choice to
 *   `SimplifyOptions` and the UV/colour seam choices to `WeldOptions`.
 * - The package's `MeshStudioConfigVersion.cmake` refuses a mismatched major at configure time; this number is
 *   what states the binary contract a plugin and its host share, the role `VN_APPFW_PLUGIN_ABI_VERSION` plays for a
 *   content plugin.
 */
#define MESHSTUDIO_KIT_ABI_VERSION 8u

#pragma once

#include <brepstudio/kit/kit_global.hpp>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Tessellation.hpp>

namespace brepstudio::kit
{

/**
 * @brief The `brep` document type's content payload: an immutable assembly source and its derived display projection.
 *
 * @details
 * - A payload derives `vn::Object` and carries its own metadata (`VN_OBJECT_META_DECL` here, `VN_OBJECT_META_IMPL`
 *   in one kit translation unit): its `Type` is the key its opener is registered under.
 * - Both handles describe the same source revision: `assembly` is the editable source snapshot and `display` is the
 *   derived `models::Model` plus `AssemblyTopology` sidecar. A null or mismatched pair is refused by the document
 *   door.
 * - The kit owns no appfw or Graphics type, so this value stays usable from a headless read and a test.
 */
struct BREPSTUDIO_KIT_API BrepDocumentPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Display name (the panels and the title use it); a file read derives it from the file name.
    vn::String display_name;

    /// The immutable source assembly; null means "this payload holds no B-rep source".
    vn::sptr<const vn::brep::Assembly> assembly;

    /// The derived display projection paired with @ref assembly; null means "no projection".
    vn::sptr<const vn::brep::TessellatedAssembly> display;

    /// The exact tessellation options @ref display was projected with; the document pins them for edit/reload.
    vn::brep::TessellationOptions tessellation_options;
};

} // namespace brepstudio::kit

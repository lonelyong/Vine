#pragma once

#include <brepstudio/kit/kit_global.hpp>

#include <cstdint>
#include <span>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Source.hpp>
#include <vine/brep/Tessellation.hpp>

namespace brepstudio::kit
{

/**
 * @brief What one editing operation over an assembly source produced: a new source snapshot and its paired
 *        projection, or a refusal.
 *
 * @details
 * - `ok && changed` is the only success shape: `assembly` and `display` are then non-null, describe the same source
 *   revision and are structurally paired (`AssemblyTopology::matchesModel()`). A refusal leaves both handles null
 *   and states why in `reason` (English diagnostic text, never a translated UI string); the input snapshot is never
 *   mutated.
 * - `elements` is the complete face/edge identity transition of the edited body from the input snapshot to the new
 *   one. `part`/`body` name the edited definition/body inside the returned `assembly`.
 * - The result is the one value a document installs atomically: source and projection move together, and a failed
 *   projection refuses the whole edit instead of returning a source revision without display.
 */
struct BREPSTUDIO_KIT_API AssemblyEditResult {
    /// Whether the operation produced a valid new source snapshot and paired projection.
    bool ok{ false };

    /// Whether a new revision was produced; false for refusals and no-ops.
    bool changed{ false };

    /// Why the edit was refused; empty on success.
    vn::String reason;

    /// New immutable source snapshot on success; null otherwise.
    vn::sptr<const vn::brep::Assembly> assembly;

    /// Derived display projection paired with @ref assembly; null otherwise.
    vn::sptr<const vn::brep::TessellatedAssembly> display;

    /// Complete old-to-new element identity transition of the edited body.
    vn::brep::ElementMap elements;

    /// Part definition index inside @ref assembly that was edited.
    std::uint32_t part{ 0 };

    /// Body index inside that part definition that was edited.
    std::uint32_t body{ 0 };
};

/**
 * @brief Deletes faces from one body definition inside an assembly snapshot and projects the new snapshot.
 *
 * @details
 * - The operation resolves @p part and @p body in @p assembly, calls `vn::brep::deleteFaces()` on that immutable body
 *   revision, and on success builds a new `Assembly` that replaces only that body within a new part definition:
 *   every other part definition, body and product node is shared with @p assembly. Editing a shared part definition
 *   changes every instance node that references it, which is the explicit source semantics (`N5`).
 * - The new assembly is projected immediately through `tessellateToAssembly(new_assembly, options, cache)`; an edit
 *   whose projection fails is refused as a whole, so a caller never receives a source snapshot without its paired
 *   display. A @p cache reuses unchanged bodies' derived projections and is owned by the caller (a document), never
 *   by the source.
 * - An unknown part/body index, an empty face request, a stale/unknown id, an all-face deletion or a backend refusal
 *   returns `ok == false` with the reason and does not mutate @p assembly or @p cache beyond a possible derived entry
 *   for an unmodified body.
 *
 * @param assembly Source assembly snapshot; borrowed and not modified.
 * @param part     Part definition index to edit.
 * @param body     Body index inside that definition.
 * @param face_ids Face element ids of that body to delete.
 * @param options  Projection options for the edited assembly.
 * @param cache    Optional derived body cache; may be null.
 * @return The edit result; `ok && changed` carries both new source and paired projection.
 */
[[nodiscard]] BREPSTUDIO_KIT_API AssemblyEditResult deleteFacesInAssembly(
  const vn::brep::Assembly& assembly,
  std::uint32_t part,
  std::uint32_t body,
  std::span<const vn::brep::ElementId> face_ids,
  const vn::brep::TessellationOptions& options = {},
  vn::brep::TessellationCache* cache = nullptr);

} // namespace brepstudio::kit

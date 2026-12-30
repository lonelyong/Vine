#pragma once

#include <brepstudio/kit/kit_global.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Address.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/models/Model.hpp>

namespace brepstudio::kit
{

/**
 * @brief Which part of a projected assembly a mesh export includes.
 *
 * @details
 * - `All` exports every projected occurrence, hidden or not.
 * - `Visible` exports every occurrence not hidden by `MeshExportSelection::hidden_occurrences`; a hidden path also
 *   hides its descendants.
 * - `Selected` exports the explicit selection in `MeshExportSelection`: selected faces, selected bodies and selected
 *   occurrences are additive; an empty selection is refused.
 */
enum class MeshExportScope : std::uint8_t
{
    All      = 0,
    Visible  = 1,
    Selected = 2,
};

/**
 * @brief How a derived mesh export assigns materials to its parts.
 *
 * @details
 * - `Single` keeps the source entry materials: BrepStudio's projected entries carry none, so the whole export uses
 *   the writer's default material and no structure-derived materials are added.
 * - `PerPart` gives each exported part-occurrence node its own derived material, shared by all of that node's face
 *   entries. Every part occurrence gets a distinct, deterministic material name
 *   (`part_<ordinal>[_<sanitized node name>]`) and a palette color, so a flat format such as OBJ exposes one
 *   `usemtl` group per part. The derived entries still share their source mesh pointer; only the derived entry and
 *   material objects differ. The `sanitized node name` keeps valid UTF-8 text and replaces unsafe ASCII bytes with
 *   `_`, so a Chinese or mixed part name stays readable while the name cannot carry whitespace or control characters.
 *   It is a flat grouping label and adds no hierarchy or transform to the format.
 * - The target format decides whether materials are written at all: STL and PLY carry none and ignore the mode.
 */
enum class MeshExportMaterialMode : std::uint8_t
{
    Single  = 0,
    PerPart = 1,
};

/**
 * @brief Explicit selection and visibility facts for one mesh export.
 *
 * @details
 * - `occurrences` are occurrence paths (whole placed part/assembly subtrees).
 * - `bodies` are occurrence-qualified placed bodies (`PlacedBody`: occurrence, `PartId`, `BodyId`).
 * - `faces` are occurrence-qualified source face addresses; their tessellated spans select only those triangles.
 * - `hidden_occurrences` are occurrence paths hidden in the view; used by `MeshExportScope::Visible`.
 */
struct MeshExportSelection {
    /// Selected occurrence paths (whole placed subtrees).
    std::vector<vn::brep::OccurrencePath> occurrences;

    /// Selected placed bodies.
    std::vector<vn::brep::PlacedBody> bodies;

    /// Selected occurrence-qualified source faces.
    std::vector<vn::brep::ElementAddress> faces;

    /// Hidden occurrence paths; a path hides itself and its descendants.
    std::vector<vn::brep::OccurrencePath> hidden_occurrences;
};

/**
 * @brief Options for deriving a mesh export model from a tessellated assembly.
 */
struct MeshExportOptions {
    /// Which occurrences/elements the export includes.
    MeshExportScope scope{ MeshExportScope::All };

    /// How face entries receive materials: unchanged/default appearance or one derived material per part node.
    MeshExportMaterialMode material_mode{ MeshExportMaterialMode::Single };

    /// Explicit selection and visibility facts; read according to @ref scope.
    MeshExportSelection selection;
};

/**
 * @brief What deriving a mesh export model produced.
 *
 * @details
 * - On success `model` is a derived generic model holding only the selected/visible occurrences and face triangles;
 *   it never mutates the document or its display projection. `Single` shares unchanged source meshes/materials;
 *   `PerPart` shares the source meshes through its derived entries but gives each part node its own material and
 *   entry objects.
 * - On refusal `model` is null and `reason` states why (English diagnostic text).
 */
struct MeshExportModelResult {
    /// Whether a non-empty derived model was produced.
    bool ok{ false };

    /// Why the derivation was refused; empty on success.
    vn::String reason;

    /// Derived generic model; null on refusal.
    vn::sptr<vn::models::Model> model;

    /// Number of nodes in @ref model.
    std::size_t nodes{ 0 };

    /// Number of placed triangles in @ref model (a shared entry counts once per placement).
    std::size_t triangles{ 0 };
};

/**
 * @brief What writing a mesh export file produced.
 */
struct MeshExportResult {
    /// Whether the file was written.
    bool ok{ false };

    /// Why the export was refused; empty on success.
    vn::String reason;

    /// Number of nodes in the derived model.
    std::size_t nodes{ 0 };

    /// Number of placed triangles written (a shared entry counts once per placement).
    std::size_t triangles{ 0 };
};

/**
 * @brief Derives a generic mesh-export model from a tessellated assembly and an explicit export scope.
 *
 * @details
 * - The source assembly and display projection must be a valid pair (`TessellatedAssembly::matches()`); the
 *   projection is never mutated. Only triangle-bearing entries are included: edge `LineMesh` entries are display
 *   geometry and are omitted from the mesh export.
 * - `All` keeps the expanded product hierarchy and shared entries. `Visible` drops hidden occurrence paths and their
 *   descendants. `Selected` accepts selected faces, bodies and occurrences additively: a selected occurrence includes
 *   its whole subtree, a selected body includes only that body's face entries, and a selected face includes only its
 *   tessellated triangle span. Per-occurrence face selections of a shared part definition produce distinct derived
 *   entries when their triangle sets differ, so two placements never leak one another's selected faces.
 * - The derived model preserves node names, local transforms and shared meshes where the filter keeps a whole entry.
 *   `MeshExportMaterialMode::Single` keeps entry materials as the projection has them (B-rep entries carry none, so
 *   one writer-default material covers the export). `MeshExportMaterialMode::PerPart` derives one material per
 *   exported part-occurrence node, with a unique deterministic name (`part_<ordinal>[_<sanitized node name>]`) and a
 *   palette color; every face entry of that node uses it. The derived model is a temporary export artifact and is not
 *   installed into the document.
 *
 * @param assembly Source assembly snapshot paired with @p display; borrowed.
 * @param display  Tessellated assembly projection; borrowed.
 * @param options  Export scope, material mode and explicit selection/visibility facts.
 * @return The derived model and counts, or a refusal with a reason.
 */
[[nodiscard]] BREPSTUDIO_KIT_API MeshExportModelResult buildMeshExportModel(
  const vn::brep::Assembly& assembly,
  const vn::brep::TessellatedAssembly& display,
  const MeshExportOptions& options = {});

/**
 * @brief Writes a derived mesh export of a tessellated assembly to a file.
 *
 * @details
 * - Calls `buildMeshExportModel()` and writes the derived model through `vn::meshio::MeshExporter`; the chosen
 *   format decides whether the writer keeps node transforms or flattens them, and `text` selects the text variant
 *   for formats that offer one.
 * - Export is not save: it writes a new file and leaves the document source, display projection, revision and dirty
 *   state untouched.
 *
 * @param assembly Source assembly snapshot paired with @p display; borrowed.
 * @param display  Tessellated assembly projection; borrowed.
 * @param output   Output file path; missing parent directories are created by the exporter.
 * @param format   Target mesh format; `MeshFormat::Unknown` is refused.
 * @param text     Whether to use the text variant for a format that offers one.
 * @param options  Export scope, material mode and explicit selection/visibility facts.
 * @return Success with written counts, or a refusal with a reason.
 */
[[nodiscard]] BREPSTUDIO_KIT_API MeshExportResult exportMesh(
  const vn::brep::Assembly& assembly,
  const vn::brep::TessellatedAssembly& display,
  const std::filesystem::path& output,
  vn::meshio::MeshFormat format,
  bool text = false,
  const MeshExportOptions& options = {});

/**
 * @brief Returns the mesh format names a user may name, in the exporter's table order.
 *
 * @return One name per writable mesh format.
 */
[[nodiscard]] BREPSTUDIO_KIT_API std::vector<vn::String> meshFormatNames();

/**
 * @brief Resolves a mesh format name (the spelling `meshFormatNames()` produces) to its enum value.
 *
 * @param name Name to resolve; matched case-sensitively against `vn::meshio::formatName()`.
 * @return The format, or `vn::meshio::MeshFormat::Unknown` when the name is not one.
 */
[[nodiscard]] BREPSTUDIO_KIT_API vn::meshio::MeshFormat meshFormatFromName(const vn::String& name);

} // namespace brepstudio::kit

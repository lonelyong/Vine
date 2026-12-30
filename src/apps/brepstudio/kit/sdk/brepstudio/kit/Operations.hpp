#pragma once

#include <brepstudio/kit/kit_global.hpp>

#include <cstddef>
#include <filesystem>

#include <brepstudio/kit/Export.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/progress/ProgressRange.hpp>

namespace brepstudio::kit
{

/**
 * @brief What one B-rep file read produced: the source assembly, its display projection and the display name.
 *
 * @details
 * - A successful read has both `assembly` and `display` non-null and an empty `reason`. A refused or cancelled read
 *   leaves the handles null and states why in `reason` (English diagnostic text, never a translated UI string).
 * - The source snapshot stays immutable after the read: a document owns it and later edits create new snapshots.
 */
struct BREPSTUDIO_KIT_API BrepFileReadResult {
    /// The immutable assembly source; null on refusal.
    vn::sptr<const vn::brep::Assembly> assembly;

    /// The generic model plus assembly topology projection paired with @ref assembly; null on refusal.
    vn::sptr<const vn::brep::TessellatedAssembly> display;

    /// Display name derived from the file name on success.
    vn::String display_name;

    /// Why the read failed or was cancelled; empty on success.
    vn::String reason;

    /**
     * @brief Reports whether the read produced both source and display values.
     *
     * @return true when `assembly` and `display` are non-null.
     */
    bool ok() const noexcept
    {
        return assembly != nullptr && display != nullptr;
    }
};

/**
 * @brief Reads a STEP, IGES or BREP file into an immutable source assembly and its display projection.
 *
 * @details
 * - The file is read through `vn::BrepIO`'s assembly reader (XCAF product structure for STEP/IGES, a synthetic part
 *   for BREP) and projected through `brep::tessellateToAssembly()`. A fresh loader is used per call so its cache
 *   dies with the call while the returned source owns its immutable `BrepShape` handles.
 * - Progress is two bands of @p progress: the file read owns `kReadShare` and reports inside through
 *   `BrepLoader::loadAssembly`; the projection owns the rest and passes its range to
 *   `brep::tessellateToAssembly()`, so a stop is also observed during projection/meshing.
 * - `options.edges` defaults to false in `brep::TessellationOptions`; callers that display B-rep edges request them
 *   explicitly (BrepStudio's format reader does).
 *
 * @param file_path The file to read; its extension selects the format.
 * @param options   Deflection, angle, normal and face/edge options for the display projection.
 * @param progress  Portion of the caller's scale this read reports into, consumed by the call; empty = unobserved.
 * @return The source and projection, or empty handles with a diagnostic reason.
 */
[[nodiscard]] BREPSTUDIO_KIT_API BrepFileReadResult readBrepFile(const std::filesystem::path& file_path,
                                                                 const vn::brep::TessellationOptions& options = {},
                                                                 vn::progress::ProgressRange progress = {});

/**
 * @brief Options for the headless one-shot B-rep to mesh conversion (the standalone CLI `convert` action).
 *
 * @details
 * - `input` is a STEP, IGES or BREP file read through the product's assembly reader; `output` is the mesh file to
 *   create or overwrite.
 * - `format` names the target mesh format. `MeshFormat::Unknown` lets the output file extension choose (`resolveMeshFormat()`
 *   is the one implementation of that rule).
 * - `text` selects the text variant for a format that offers both; a format without one has a single encoding.
 * - `material_mode` selects one default material or one derived material per exported part (`MeshExportMaterialMode`).
 */
struct BREPSTUDIO_KIT_API ConvertOptions {
    /// Input B-rep file; its extension selects the reader.
    std::filesystem::path input;

    /// Output mesh file (created or overwritten).
    std::filesystem::path output;

    /// Target mesh format; `Unknown` lets @ref output's extension decide.
    vn::meshio::MeshFormat format{ vn::meshio::MeshFormat::Unknown };

    /// Whether to use a format's text variant.
    bool text{ false };

    /// Whether the mesh uses one material or one derived material per exported part.
    MeshExportMaterialMode material_mode{ MeshExportMaterialMode::Single };
};

/**
 * @brief What one headless B-rep to mesh conversion produced.
 *
 * @details
 * - On success `ok` is true and `reason` is empty; on refusal `ok` is false and `reason` names the failure or the stop
 *   in English diagnostic text.
 * - `nodes` and `triangles` are the derived export's counts (a shared entry counts once per placement).
 */
struct BREPSTUDIO_KIT_API ConvertResult {
    /// Whether the input was converted and the output file was written.
    bool ok{ false };

    /// Why the conversion was refused or cancelled; empty on success.
    vn::String reason;

    /// Number of nodes in the derived export model.
    std::size_t nodes{ 0 };

    /// Number of placed triangles written (a shared entry counts once per placement).
    std::size_t triangles{ 0 };
};

/**
 * @brief Resolves the mesh format a conversion writes.
 *
 * @details
 * - An explicit `options.format` wins over the output extension; `MeshFormat::Unknown` asks the extension. This is
 *   the ONE implementation of that rule, called by `convertBrepFile()` and by the CLI action that reports the format.
 *
 * @param options Conversion options; only @p format and @p output are read.
 * @return The format to write, or `MeshFormat::Unknown` when neither names a writable format.
 */
[[nodiscard]] BREPSTUDIO_KIT_API vn::meshio::MeshFormat resolveMeshFormat(const ConvertOptions& options);

/**
 * @brief Reads a B-rep file and writes its derived triangle geometry as a mesh file.
 *
 * @details
 * - This is the standalone CLI `convert` action's orchestration: it composes `readBrepFile()` with `exportMesh()` and the default all-scope
 *   export. The file is read through the product's assembly reader and projected with the default tessellation
 *   options (edges are not requested because mesh formats carry triangles); the derived export model is temporary and
 *   never installed into a document.
 * - Conversion is a derived mesh artifact, not a round-trip save: STEP/IGES/BREP structure, names, shared definitions
 *   and edits are not written back to a B-rep format.
 * - Progress is one scale with two bands: the read owns `[0, 0.9)` and the export owns the rest; a stop is observed
 *   before the read, through the read's own range and before the write, and a stopped run writes no file. A stop
 *   answers `ok == false` with the cancellation diagnostic.
 * - Missing paths, an unresolved format, a read failure or a write failure answer `ok == false` with the reason and
 *   leave no partial value in the result.
 *
 * @param options  Input, output, format, encoding, material mode.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return Success with written counts, or a refusal with a reason.
 */
[[nodiscard]] BREPSTUDIO_KIT_API ConvertResult convertBrepFile(const ConvertOptions& options,
                                                               vn::progress::ProgressRange progress = {});

} // namespace brepstudio::kit

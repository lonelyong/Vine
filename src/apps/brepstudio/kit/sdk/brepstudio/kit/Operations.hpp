#pragma once

#include <brepstudio/kit/kit_global.hpp>

#include <filesystem>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Source.hpp>
#include <vine/brep/Tessellation.hpp>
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
 *   `BrepLoader::loadAssembly`; the projection owns the rest. The projection has no cancellation seam, so a stop is
 *   observed before the read, inside the read and between the bands.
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

} // namespace brepstudio::kit

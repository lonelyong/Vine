#pragma once

#include "kit_global.hpp"

#include <compare>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/io/IoError.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "Operation.hpp"

/**
 * @brief The mesh algorithms, as functions on an in-memory `models::Model`.
 *
 * @details
 * - This is the kit, not the product: it knows a model and a file path and nothing else, so a program with no
 *   document, no command layer and no view can still simplify a mesh (`G2` / `G5`). The content plugin's
 *   commands, the openers and the front ends are consumers, never the other way round - nothing here includes
 *   `vine/appfw` or `vine/graphics`, and that absence is the contract.
 * - These headers are the product's SDK: they are installed, and a third-party plugin compiles against them and
 *   links `meshstudio::Kit` (`find_package(MeshStudio)`). A change to a signature, a struct's layout or an
 *   enum's width bumps `MESHSTUDIO_KIT_ABI_VERSION` and the plugin is rebuilt.
 * - Every operation takes the model by reference and reports what it did in an `OperationResult`; an operation
 *   that finds nothing to do answers `ok` with `changed == false` instead of pretending to have worked.
 * - The free functions are the algorithms. An `Operation` is the same algorithm with its options bound to an
 *   object, so a caller can configure a step once and apply it to several models; `runOperations()` applies a list
 *   of them in order. An operation calls its function and does not reimplement it (`G1`).
 * - The functions do not broadcast: a caller that owns a document decides when to announce the change
 *   (`MeshDocument::commitChange()` in the plugin). That split is what lets the kit be linked by a test or a
 *   tool that has no document at all.
 */
namespace meshstudio::kit
{

/**
 * @brief The open lower end of the triangle-ratio domain: a ratio must be GREATER than this.
 *
 * @details
 * - The domain is ONE definition with two readers: `simplify()` refuses a value outside it, and the `simplify`
 *   command declaration states the same interval so a call is refused before the instance exists (`G1`, `G6`;
 *   `.ai/design/appfw-command-constraints.md` 2.10).
 * - Removing every triangle is not a simplification, so the lower end is exclusive.
 */
inline constexpr double kMinimumTriangleRatio{ 0.0 };

/// The closed upper end of the triangle-ratio domain: a ratio may BE this value, which keeps every triangle.
inline constexpr double kMaximumTriangleRatio{ 1.0 };

/**
 * @brief Whether clustering may move mesh-boundary vertices or must keep them in place.
 *
 * @note
 * - The width is stated because the value travels in `SimplifyOptions`, which a plugin passes across the DLL boundary.
 */
enum class SimplifyBoundary : std::uint8_t
{
    Free,     ///< Boundary vertices take part in clustering like interior vertices.
    Preserve, ///< Each boundary vertex is its own cluster, so the mesh outline does not move.
};

/**
 * @brief Options for simplifying a model in memory.
 *
 * @details
 * - `ratio` is the fraction of triangles to KEEP, in `(kMinimumTriangleRatio, kMaximumTriangleRatio]`. It is a target,
 *   not a promise: the grid the operation reduces with can only hit the counts its own cells allow, so the result is
 *   the resolution whose triangle count is closest to `ratio * triangleCount()`.
 * - `boundary` decides whether vertices on open edges may collapse into cells with other vertices. `Preserve` locks
 *   every boundary vertex into its own cluster, so the silhouette and open borders stay exact at the price of a
 *   coarser reachable reduction.
 */
struct SimplifyOptions {
    double ratio{ 0.5 };
    SimplifyBoundary boundary{ SimplifyBoundary::Free };
};

/**
 * @brief Names of `SimplifyBoundary`, in the canonical spelling order used by the GUI and CLI declarations.
 *
 * @return `{ "free", "preserve" }`.
 */
inline std::vector<vn::String> simplifyBoundaryNames()
{
    return { u8"free", u8"preserve" };
}

/**
 * @brief Returns the canonical token of one `SimplifyBoundary` value.
 *
 * @param boundary Value to name.
 * @return `"free"` or `"preserve"`; empty for an out-of-range enum value.
 */
inline vn::String simplifyBoundaryName(const SimplifyBoundary boundary)
{
    switch (boundary) {
        case SimplifyBoundary::Free: return u8"free";
        case SimplifyBoundary::Preserve: return u8"preserve";
    }
    return {};
}

/**
 * @brief Parses one canonical `SimplifyBoundary` token.
 *
 * @param name Token to parse.
 * @return The value, or `std::nullopt` when @p name is not a declared spelling.
 */
inline std::optional<SimplifyBoundary> simplifyBoundaryFromName(const vn::String& name)
{
    for (const vn::String& candidate : simplifyBoundaryNames()) {
        if (name == candidate) {
            return candidate == u8"preserve" ? SimplifyBoundary::Preserve : SimplifyBoundary::Free;
        }
    }
    return std::nullopt;
}

/**
 * @brief How `generateNormals()` shades faces.
 *
 * @note
 * - The width is stated because the value travels in `GenerateNormalsOptions` across the DLL boundary.
 */
enum class NormalShading : std::uint8_t
{
    Smooth, ///< One normal per shared vertex, across every face that meets there.
    Auto,   ///< Smooth across connected faces whose normals fit inside the crease angle; split sharper edges.
    Flat,   ///< One face normal per triangle corner.
};

/**
 * @brief How a face's normal contributes to a smooth vertex normal.
 *
 * @note
 * - The width is stated because the value travels in `GenerateNormalsOptions` across the DLL boundary.
 */
enum class NormalWeighting : std::uint8_t
{
    Area,    ///< Weight by the face's area vector (the default smooth answer).
    Angle,   ///< Weight by the corner angle at the vertex.
    Uniform, ///< Average unit face normals equally.
};

/// The lower and upper ends of the crease-angle domain, in degrees; both ends are admissible.
inline constexpr double kMinimumCreaseAngleDegrees{ 0.0 };
inline constexpr double kMaximumCreaseAngleDegrees{ 180.0 };

/**
 * @brief Options for generating normals on a model in memory.
 *
 * @details
 * - `shading` picks the normal topology: `Smooth` keeps the vertex set, `Flat` splits each face into its own corner
 *   vertices, and `Auto` splits a corner only where the faces around it exceed `crease_angle_degrees`.
 * - `crease_angle_degrees` is the maximum angle between connected face normals that still shades smoothly in `Auto`
 *   mode, in `[kMinimumCreaseAngleDegrees, kMaximumCreaseAngleDegrees]`; the default 30 degrees is the common
 *   auto-smooth threshold. `Smooth` and `Flat` ignore it.
 * - `weighting` decides how a face pulls a smooth vertex normal. `Area` matches the historic smooth normal, `Angle`
 *   weights by the geometric angle at the corner, and `Uniform` gives every face the same say. `Flat` ignores it.
 */
struct GenerateNormalsOptions {
    NormalShading shading{ NormalShading::Smooth };
    double crease_angle_degrees{ 30.0 };
    NormalWeighting weighting{ NormalWeighting::Area };
};

/**
 * @brief Names of `NormalShading`, in the canonical spelling order used by the GUI and CLI declarations.
 *
 * @return `{ "smooth", "auto", "flat" }`.
 */
inline std::vector<vn::String> normalShadingNames()
{
    return { u8"smooth", u8"auto", u8"flat" };
}

/**
 * @brief Returns the canonical token of one `NormalShading` value.
 *
 * @param shading Value to name.
 * @return The token, or an empty string for an out-of-range enum value.
 */
inline vn::String normalShadingName(const NormalShading shading)
{
    switch (shading) {
        case NormalShading::Smooth: return u8"smooth";
        case NormalShading::Auto: return u8"auto";
        case NormalShading::Flat: return u8"flat";
    }
    return {};
}

/**
 * @brief Parses one canonical `NormalShading` token.
 *
 * @param name Token to parse.
 * @return The value, or `std::nullopt` when @p name is not a declared spelling.
 */
inline std::optional<NormalShading> normalShadingFromName(const vn::String& name)
{
    for (const vn::String& candidate : normalShadingNames()) {
        if (name == candidate) {
            if (candidate == u8"auto") {
                return NormalShading::Auto;
            }
            if (candidate == u8"flat") {
                return NormalShading::Flat;
            }
            return NormalShading::Smooth;
        }
    }
    return std::nullopt;
}

/**
 * @brief Names of `NormalWeighting`, in the canonical spelling order used by the GUI and CLI declarations.
 *
 * @return `{ "area", "angle", "uniform" }`.
 */
inline std::vector<vn::String> normalWeightingNames()
{
    return { u8"area", u8"angle", u8"uniform" };
}

/**
 * @brief Returns the canonical token of one `NormalWeighting` value.
 *
 * @param weighting Value to name.
 * @return The token, or an empty string for an out-of-range enum value.
 */
inline vn::String normalWeightingName(const NormalWeighting weighting)
{
    switch (weighting) {
        case NormalWeighting::Area: return u8"area";
        case NormalWeighting::Angle: return u8"angle";
        case NormalWeighting::Uniform: return u8"uniform";
    }
    return {};
}

/**
 * @brief Parses one canonical `NormalWeighting` token.
 *
 * @param name Token to parse.
 * @return The value, or `std::nullopt` when @p name is not a declared spelling.
 */
inline std::optional<NormalWeighting> normalWeightingFromName(const vn::String& name)
{
    for (const vn::String& candidate : normalWeightingNames()) {
        if (name == candidate) {
            if (candidate == u8"angle") {
                return NormalWeighting::Angle;
            }
            if (candidate == u8"uniform") {
                return NormalWeighting::Uniform;
            }
            return NormalWeighting::Area;
        }
    }
    return std::nullopt;
}

/**
 * @brief Options for one headless file-to-file mesh job (a standalone CLI product action).
 *
 * @details
 * - This is the common input/output/format/encoding contract for the file actions `convert`, `simplify` and
 *   `generate-normals`: where no document is open (a shell script, CI), they compose the kit's load and export around
 *   one operation. The document commands act on an in-memory `Model` instead.
 * - It converts format and encoding as part of the job; processing is stated by the operation-specific options beside
 *   this value (`SimplifyOptions`, `GenerateNormalsOptions`), never as a flag of a conversion.
 */
struct MeshFileOptions {
    std::filesystem::path  input;
    std::filesystem::path  output;
    vn::meshio::MeshFormat format{ vn::meshio::MeshFormat::Unknown };
    bool                   text{ false };
};

/**
 * @brief The world-space extent of a model, in the units the file stated.
 *
 * @details
 * - The walk applies every node's transform on the way down, so the answer is the box of what is DRAWN, not the
 *   union of the meshes' local boxes: a node that scales its child changes the child's extent.
 * - It is the viewer's read-only query (the structure panel shows the size and a node's figures). Where the box of
 *   a built scene lives is `graphics::Scene::boundingBox()`; this one works without a scene, on the model alone.
 *
 * @note
 * - The loader never rescales (`N1`), so the numbers are the source's own units - which is what makes showing them
 *   worth anything.
 */
struct ModelBounds {
    vn::math::Vec3d minimum{};
    vn::math::Vec3d maximum{};
    /// true when the model states no drawable vertex at all (an empty document, or one whose nodes are unreachable).
    bool empty{ true };

    /**
     * @brief The box's extent along each axis.
     *
     * @return `maximum - minimum`; the zero vector when the box is empty.
     */
    vn::math::Vec3d size() const
    {
        return empty ? vn::math::Vec3d{} : maximum - minimum;
    }
};

/**
 * @brief The loader options every operation uses.
 *
 * @details
 * - Scaling is DISABLED on purpose: an operation moves or transforms a model's geometry, so it must not
 *   change the coordinates the source stated. `ScaleMode::Auto` (the loader's default, built for robot
 *   packages) would rewrite a model's units as a side effect.
 * - The content cache is OFF, and that is a correctness rule before it is a cost one: a cache hit answers the very
 *   object an earlier read answered, and the document MUTATES the model it holds in place (`simplify`,
 *   `generate_normals`), so a shared loader would hand a later open or reload the edited model under the original
 *   file's key. Turning it off also skips the content fingerprint, which would otherwise read the whole file a
 *   second time before the parser runs (`meshstudio.md` 2.18).
 *
 * @return Options with scaling disabled and no content cache.
 */
inline vn::meshio::MeshLoader::Options loadOptions()
{
    vn::meshio::MeshLoader::Options options;
    options.scale_mode    = vn::meshio::MeshLoader::ScaleMode::Disabled;
    options.content_cache = false;
    return options;
}

/**
 * @brief Renders a path as the diagnostic text the operation results carry.
 *
 * @param path Path to render.
 * @return The path in the platform's local encoding, as a Vine string.
 */
MESHSTUDIO_KIT_API vn::String pathText(const std::filesystem::path& path);

/**
 * @brief The output formats a user may name, in the exporter's table order.
 *
 * @details
 * - The list is `vn::meshio::allFormats()` and each spelling is `vn::meshio::formatName()`, so the `--format` choices
 *   and the exporter's own vocabulary cannot drift (`G1`): a format added to meshio's table appears here without a
 *   second list. Ranging the enum instead would name its last enumerator here, which is the second list this
 *   function exists to avoid.
 *
 * @return One name per writable format.
 */
MESHSTUDIO_KIT_API std::vector<vn::String> formatNames();

/**
 * @brief Resolves a format name (the spelling `formatNames()` produces) to its enum value.
 *
 * @param name Name to resolve; matched case-sensitively against `vn::meshio::formatName()`.
 * @return The format, or `MeshFormat::Unknown` when the name is not one.
 */
MESHSTUDIO_KIT_API vn::meshio::MeshFormat formatFromName(const vn::String& name);

/**
 * @brief Reads a mesh model file into an in-memory `models::Model`, keeping its structure.
 *
 * @details
 * - The one loader the product uses: a mesh format goes through `MeshLoader::load()` with scaling disabled, so a
 *   read never rewrites a coordinate and the loaded model is owned by the caller. The opened document and the
 *   standalone CLI `convert` action both go through here.
 * - MeshStudio is a mesh product: its format table is `vn::meshio`'s, and B-rep formats (STEP, IGES, BREP) are
 *   read by BrepStudio through `vn::brepio` and the B-rep source layer (`brep-source.md`). A B-rep suffix is not a
 *   format this loader claims and answers `IoError::Unsupported` before any file work.
 * - The read's progress is the loader's own: `MeshLoader` reports byte-level progress and honours cancellation
 *   through the same `ProgressRange`, so this function passes @p progress straight through and adds nothing.
 *
 * @param input    File to read; its extension selects the mesh format.
 * @param progress Where this read reports on the caller's scale, consumed; empty = unobserved.
 * @return The loaded model, or the failure class (see `MeshLoader::load`; `Cancelled` when asked to stop,
 *         `Unsupported` for a non-mesh format).
 */
MESHSTUDIO_KIT_API vn::io::Result<vn::sptr<vn::models::Model>> loadModel(const std::filesystem::path& input, vn::progress::ProgressRange progress = {});

/**
 * @brief Writes an in-memory model to a file in the chosen format.
 *
 * @details
 * - A `Model` carries no file name, so the format is stated here: the export REQUEST owns it, the document
 *   does not. The exporter applies its own flattening rule for a format that cannot carry transforms.
 *
 * @param model  Model to write; borrowed for the call.
 * @param output File to write; missing parent directories are created by the exporter.
 * @param format Target format.
 * @param text   Text variant for a format that offers both (STL, PLY, FBX).
 * @return IoError::Ok on success, otherwise the exporter's failure class.
 */
MESHSTUDIO_KIT_API vn::io::IoError exportModel(const vn::models::Model& model, const std::filesystem::path& output, vn::meshio::MeshFormat format, bool text);

/**
 * @brief Measures a model's world-space extent (see `ModelBounds`).
 *
 * @details
 * - Every node's transform is applied on the way down and every entry's drawn vertices are boxed: only triangle
 *   corners and line segment ends count, so vertices stored without a topology reference do not stretch the box.
 *   A cyclic node reference is cut at the second visit instead of recursing forever, the same rule
 *   `graphics::sceneFromModel()` applies to a malformed file.
 *
 * @param model Model to measure; borrowed for the call.
 * @return The box, `empty` when the model draws nothing.
 */
MESHSTUDIO_KIT_API ModelBounds modelBounds(const vn::models::Model& model);

/**
 * @brief Replaces a mesh's normal channel with area-weighted per-vertex normals.
 *
 * @details
 * - The weight is the triangle's area vector (its cross product), so a large face steers a shared vertex more
 *   than a sliver does, and the result is a smooth surface normal rather than an average of unit face normals.
 * - The accumulation is keyed by geometric position, because the loader keeps per-corner vertices: corners that
 *   meet at one point share their smooth normal even when their vertex indices differ.
 * - The vertex set does not change: this is the smooth answer, and it is also why the panel's vertex and
 *   triangle counts stay where they were.
 * - It is the area-weighted smooth channel the clustered result of `simplify`, the opener's "a source without
 *   normals still needs some to be drawn" and default `generateNormals()` use.
 *
 * @param mesh Mesh to author; its faces are read through the mesh's own triangle topology, so a quad or mixed
 *             mesh is accepted and keeps its vertices.
 */
MESHSTUDIO_KIT_API void smoothNormals(vn::models::Mesh& mesh);

/**
 * @brief Simplifies a model in memory by clustering its vertices into a grid of cells.
 *
 * @details
 * - Every mesh with faces is reduced independently: the vertices its valid triangles name are clustered into one
 *   cell of a grid that spans their box, each cell becomes one vertex (the average of the vertices in it), and
 *   triangles that collapse onto a cell are dropped. Stored vertices no triangle names are ignored while clustering
 *   and do not survive a reduction, so the reduced mesh stores only the vertices its surviving triangles use. The
 *   grid's resolution is the one whose triangle count lands closest to `ratio * triangleCount()`, so the ratio is a
 *   target the geometry can actually reach.
 * - The approach is deliberately the robust one: a vertex clustering cannot produce a non-manifold result or a
 *   self-intersection that was not there before, which a greedy edge collapse can, and it is deterministic -
 *   the same input and ratio always produce the same mesh. The resolution search clamps its candidate grid to the
 *   implementation's resolution cap, so a target above the cap's triangle capacity still measures the closest legal
 *   grid instead of falling back to the coarsest one.
 * - `options.boundary == SimplifyBoundary::Preserve` locks every vertex on an open boundary (an edge used by one
 *   valid triangle, matched by geometric endpoint positions so per-corner loader output is handled) into its own
 *   cluster. The outline stays exact while interior vertices still cluster; the resolution search spends its third
 *   measurement on a coarser grid so a locked boundary still reduces.
 * - A mesh the grid cannot reduce without destroying it is left untouched, and the model is not marked changed
 *   when nothing at all was reduced: a caller then has nothing to announce.
 * - Progress is reported per mesh, weighted by its triangle count, and per pass within a mesh (each resolution
 *   measurement, the clustering and the rebuild); the run's cancellation is polled between those passes. A cancelled
 *   run returns `ok` with `changed == false` and leaves the model EXACTLY as it was - the entries are only written
 *   back when the whole run completed, so "stop" can never leave half a model simplified.
 *
 * @param model    Model to transform in place; borrowed for the call.
 * @param options  Ratio in (0, 1] and boundary policy.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` with `changed` telling whether any mesh was reduced; `ok == false` with a diagnostic otherwise. A
 *         cancelled run reports `ok == true`, `changed == false` and a message saying so - cancellation is not a
 *         failure of the operation.
 */
MESHSTUDIO_KIT_API OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options, vn::progress::ProgressRange progress);

/**
 * @brief Simplifies a model with no progress reporting and no cancellation.
 *
 * Same as the range-taking overload with an empty range.
 *
 * @param model   Model to transform; borrowed for the call.
 * @param options Ratio in (0, 1] and boundary policy.
 * @return `ok` with `changed` telling whether any mesh was reduced; `ok == false` with a diagnostic otherwise.
 */
MESHSTUDIO_KIT_API OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options);

/**
 * @brief Authors a normal channel on a model in memory.
 *
 * @details
 * - `NormalShading::Smooth` replaces the normal channel of every mesh that states faces without adding vertices;
 *   `weighting` selects area, corner-angle or uniform face weights. The accumulation is keyed by geometric position,
 *   so per-corner loader output smooths as one surface. A mesh whose normals already match is left alone, and a run
 *   that changes no mesh reports `changed == false`.
 * - `NormalShading::Auto` connects faces across shared geometric edges when their unit normals differ by at most
 *   `options.crease_angle_degrees`, splits vertices at sharper edges and emits an indexed triangle mesh whose
 *   vertices are deduplicated by (position, group, UV, colour). A crease angle of 180 shades fully smooth, 0 keeps
 *   only coplanar neighbours together. `weighting` applies per group as in Smooth.
 * - `NormalShading::Flat` rebuilds each such mesh as a triangle soup with one face normal per corner. That is a
 *   geometry change (more vertices, no indices), and it is what makes the faces visibly flat. A source channel whose
 *   length disagrees with the positions is dropped from the result (the mesh consumers' own channel rule); a quad or
 *   mixed mesh is normalized to its triangle soup.
 * - A model with no mesh stating faces is a genuine refusal, not an empty success: there is nothing to author.
 * - Progress is weighted by the triangle count of the meshes with faces; cancellation is polled between meshes and
 *   after the last report, and the result is staged until the whole run completes. A cancelled run returns `ok` with
 *   `changed == false` and leaves the model untouched.
 *
 * @param model    Model to transform in place; borrowed for the call.
 * @param options  Shading mode, crease angle in degrees and smooth-normal weighting; invalid values are refused.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` on success (with `changed` telling whether any mesh changed); `ok == false` with a diagnostic when
 *         there was no face to author a normal for.
 */
MESHSTUDIO_KIT_API OperationResult generateNormals(vn::models::Model& model, const GenerateNormalsOptions& options, vn::progress::ProgressRange progress);

/**
 * @brief Authors normals with no progress reporting and no cancellation.
 *
 * @param model   Model to transform; borrowed for the call.
 * @param options Shading mode, crease angle and weighting.
 * @return `ok` on success (with `changed` telling whether any mesh changed); `ok == false` with a diagnostic when
 *         there was no face to author a normal for or an option is invalid.
 */
MESHSTUDIO_KIT_API OperationResult generateNormals(vn::models::Model& model, const GenerateNormalsOptions& options);

/**
 * @brief Whether a weld may merge across one attribute seam or must preserve it.
 *
 * @note
 * - The width is stated because the value travels in `WeldOptions` across the DLL boundary.
 */
enum class WeldSeamMode : std::uint8_t
{
    Preserve, ///< Vertices with different UV coordinates (or colours) stay separate.
    Merge,    ///< Vertices merge by position alone; the first source vertex's attribute wins.
};

/**
 * @brief Options for welding coincident vertices in memory.
 */
struct WeldOptions {
    double tolerance{ 0.0001 }; ///< Maximum merge distance in model units; finite and non-negative; 0 = exact.
    WeldSeamMode uv_seams{ WeldSeamMode::Preserve }; ///< Whether a differing texture coordinate blocks a merge.
    WeldSeamMode colour_seams{ WeldSeamMode::Preserve }; ///< Whether a differing vertex colour blocks a merge.
};

/**
 * @brief Names of `WeldSeamMode`, in the canonical spelling order used by the GUI and CLI declarations.
 *
 * @return `{ "preserve", "merge" }`.
 */
inline std::vector<vn::String> weldSeamNames()
{
    return { u8"preserve", u8"merge" };
}

/**
 * @brief Returns the canonical token of one `WeldSeamMode` value.
 *
 * @param mode Value to name.
 * @return `"preserve"` or `"merge"`; empty for an out-of-range enum value.
 */
inline vn::String weldSeamName(const WeldSeamMode mode)
{
    switch (mode) {
        case WeldSeamMode::Preserve: return u8"preserve";
        case WeldSeamMode::Merge: return u8"merge";
    }
    return {};
}

/**
 * @brief Parses one canonical `WeldSeamMode` token.
 *
 * @param name Token to parse.
 * @return The value, or `std::nullopt` when @p name is not a declared spelling.
 */
inline std::optional<WeldSeamMode> weldSeamFromName(const vn::String& name)
{
    for (const vn::String& candidate : weldSeamNames()) {
        if (name == candidate) {
            return candidate == u8"merge" ? WeldSeamMode::Merge : WeldSeamMode::Preserve;
        }
    }
    return std::nullopt;
}

/**
 * @brief Welds coincident vertices per mesh entry, honoring the UV/colour seam policies, and re-authors smooth normals.
 *
 * @details
 * - Vertices within @p options.tolerance merge greedily in source order; a differing texture coordinate or colour
 *   blocks a merge only while its `WeldSeamMode` is `Preserve` (the default). Faces that collapse are dropped; a mesh
 *   whose faces would all collapse refuses the whole run. The result is indexed with the same face layout.
 *
 * @param model   Model to transform in place.
 * @param options Weld distance, UV seam policy and colour seam policy.
 * @return `ok` with `changed`; `ok == false` with a diagnostic for an invalid tolerance/seam mode or total collapse.
 */
MESHSTUDIO_KIT_API OperationResult weldVertices(vn::models::Model& model, const WeldOptions& options);

/**
 * @brief Welds coincident vertices with progress and cancellation.
 *
 * Same algorithm as the range-less overload; weights work by vertex and face-corner counts and leaves the model
 * untouched when the run is stopped.
 *
 * @param model    Model to transform in place.
 * @param options  Weld distance and merge rule.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` with `changed`; `ok == false` for an invalid tolerance or total collapse; cancellation is `ok` with
 *         `changed == false`.
 */
MESHSTUDIO_KIT_API OperationResult weldVertices(vn::models::Model& model, const WeldOptions& options,
                                                vn::progress::ProgressRange progress);

/**
 * @brief Removes vertices no face corner of an indexed mesh references.
 *
 * @param model Model to transform in place.
 * @return `ok` with `changed`; a no-op reports `changed == false` and a message.
 */
MESHSTUDIO_KIT_API OperationResult compactVertices(vn::models::Model& model);

/**
 * @brief Removes unreferenced vertices with progress and cancellation.
 *
 * @param model    Model to transform in place.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` with `changed`; cancellation is `ok` with `changed == false` and leaves the model untouched.
 */
MESHSTUDIO_KIT_API OperationResult compactVertices(vn::models::Model& model, vn::progress::ProgressRange progress);

/**
 * @brief Reverses every face's winding and negates each mesh entry's normal channel.
 *
 * @param model Model to transform in place.
 * @return `ok` with `changed`; `ok == false` when the model holds no mesh with faces.
 */
MESHSTUDIO_KIT_API OperationResult flipNormals(vn::models::Model& model);

/**
 * @brief Reverses face winding and negates normals with progress and cancellation.
 *
 * @param model    Model to transform in place.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` with `changed`; cancellation is `ok` with `changed == false` and leaves the model untouched.
 */
MESHSTUDIO_KIT_API OperationResult flipNormals(vn::models::Model& model, vn::progress::ProgressRange progress);

/**
 * @brief Renames one node of a model.
 *
 * @details
 * - The node's name is model structure, not geometry: the node array is copied and replaced, while meshes and
 *   materials keep their shared identity, so the edit is safe on a shallow working copy (`MeshDocument::beginEdit()`).
 * - A model that names an out-of-range node is refused; renaming a node to the name it already has answers `ok`
 *   with `changed == false`.
 *
 * @param model Model to transform in place; borrowed for the call.
 * @param node  Node index into `Model::nodes()`.
 * @param name  New node name; may be empty (an unnamed node).
 * @return `ok` with `changed`; `ok == false` with a diagnostic when @p node is out of range.
 */
MESHSTUDIO_KIT_API OperationResult renameNode(vn::models::Model& model, std::uint32_t node, const vn::String& name);

/**
 * @brief One triangle of a model, as an element edit addresses it.
 *
 * @details
 * - `entry` is an index into `Model::meshes()` (a mesh plus the material it uses); `triangle` is the ordinal
 *   `Mesh::triangleAt()` reports for that mesh, which is also the primitive id a ray query reports.
 * - The ordinal is a fact of the CURRENT mesh revision: a face edit renumbers the triangles after the removed
 *   ones, so a set of references is only valid until the next content change.
 */
struct TriangleRef {
    std::uint32_t entry{ 0 };    ///< Index into `Model::meshes()`.
    std::uint32_t triangle{ 0 }; ///< Triangle ordinal inside that entry's mesh.

    friend bool operator==(const TriangleRef&, const TriangleRef&) = default;

    friend auto operator<=>(const TriangleRef&, const TriangleRef&) = default;
};

/**
 * @brief Removes the named triangles from a model's mesh entries.
 *
 * @details
 * - References are grouped by entry. Each affected entry keeps its surviving triangles in source order and
 *   gets a new index stream; its vertex channels are ADOPTED rather than copied, so the edit costs what it
 *   changes (indices), not what it keeps (vertices). A non-indexed mesh becomes indexed over the same
 *   vertices; a quad or mixed mesh is normalized to the triangle mesh its own `toTriangleMesh()` produces.
 * - The vertex count therefore does not fall on a delete (unreferenced vertices stay stored); the triangle
 *   count does. An entry whose last triangle goes is removed and every node's `meshes` list is remapped, so
 *   no empty entry reaches the exporter.
 * - The authored normal channel is carried as it was: deleting triangles moves no vertex, so re-deriving
 *   normals stays `generate_normals`'s job.
 * - An out-of-range reference is ignored rather than trusted, so a stale view selection cannot remove an
 *   unrelated triangle.
 *
 * @param model     Model to transform in place; borrowed for the call.
 * @param triangles Triangles to remove; empty or entirely out of range is a no-op.
 * @return `ok` with `changed` telling whether any triangle went; `ok == false` with a diagnostic otherwise.
 */
MESHSTUDIO_KIT_API OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles);

/**
 * @brief Removes triangles with progress and cancellation.
 *
 * Same algorithm as the range-less overload; weights work by the triangle counts of the affected entries and
 * leaves the model untouched when the run is stopped.
 *
 * @param model     Model to transform in place.
 * @param triangles Triangles to remove.
 * @param progress  Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` with `changed`; cancellation is `ok` with `changed == false`.
 */
MESHSTUDIO_KIT_API OperationResult deleteTriangles(vn::models::Model& model, std::span<const TriangleRef> triangles,
                                                   vn::progress::ProgressRange progress);

/**
 * @brief How much of a model a merge flattens.
 *
 * @note
 * - The width is stated because the value travels in `MergeOptions`, which a plugin passes across the DLL boundary:
 *   letting the implementation pick it would make a rebuild the only way to notice it changed.
 */
enum class MergeScope : std::uint8_t
{
    /// The roots the caller names (the view's selected subtree).
    Selection,
    /// The whole model (the root).
    Model,
};

/**
 * @brief Options for flattening a model's node subtrees.
 */
struct MergeOptions {
    /// Which scope the merge uses; `Selection` reads the roots the caller passes.
    MergeScope scope{ MergeScope::Model };
};

/**
 * @brief What a merge produced.
 *
 * @details
 * - `node` is the merged node's index in the transformed model; a caller with a view selects it to show the
 *   result. It is 0 when the merge did not change anything.
 */
struct MergeResult {
    OperationResult result;    ///< Success, change and diagnostic facts.
    std::uint32_t   node{ 0 }; ///< The merged node's index, or the unchanged node's index.
};

/**
 * @brief Flattens the named node subtrees (or the whole model) into one node, preserving materials and world geometry.
 *
 * @details
 * - Every selected subtree is walked with its accumulated transform; a node referenced twice contributes two
 *   placements. A root whose ancestor is also selected is dropped, so a subtree is never baked twice.
 * - Positions are baked by the placement's transform, normals by its inverse-transpose, and the winding swaps
 *   when the linear part's determinant is negative.
 * - Triangles are grouped by `models::Material` identity (null is its own group). The result is ONE node with
 *   an identity transform under the selected roots' nearest common ancestor, holding one entry per material,
 *   each with its own compacted vertex arrays and index buffer. Entries no surviving node references are
 *   pruned, so no orphan reaches the exporter.
 * - A subtree that contains a node a surviving parent outside the selection also draws is REFUSED: removing
 *   the node would silently remove that outside placement.
 * - A single node with nothing to bake (no children, one entry, identity placement) reports `changed == false`.
 *
 * @param model   Model to transform in place; borrowed for the call.
 * @param roots   Node indices to flatten; empty means the model root.
 * @param options Scope choice; `Selection` flattens `roots`, `Model` flattens the root.
 * @return The operation result and the merged node's index; `ok == false` with a diagnostic on refusal.
 */
MESHSTUDIO_KIT_API MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots, const MergeOptions& options = {});

/**
 * @brief Flattens node subtrees with progress and cancellation.
 *
 * Same algorithm as the range-less overload; reports across placement baking and per-material compaction and leaves
 * the model untouched when the run is stopped.
 *
 * @param model    Model to transform in place.
 * @param roots    Node indices to flatten; empty means the model root.
 * @param options  Scope choice.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return The merge result; cancellation reports `ok == true`, `changed == false` and the cancellation message.
 */
MESHSTUDIO_KIT_API MergeResult mergeNodes(vn::models::Model& model, std::span<const std::uint32_t> roots,
                                          const MergeOptions& options, vn::progress::ProgressRange progress);

/**
 * @brief Applies operations to a model in order, reporting the chain as one progress scale.
 *
 * @details
 * - Each operation is applied to the same model, in the order given: a step sees what the steps before it left.
 * - The run STOPS at the first operation that answers `ok == false`; the later steps do not run, and the message
 *   names the step that stopped it (`"<name>: <reason>"`).
 * - `changed` is the logical or of the steps that ran, so a chain whose later step fails still reports that an
 *   earlier one modified the model.
 * - An empty list is an unchanged success. A null pointer in @p operations is refused before it is called.
 * - The range is SHARED out as one scale: step `i` of `n` reports into `[i/n, (i+1)/n]`, so the composite fraction
 *   stays monotonic. Each step is handed its own sub-range carved from it, and the cancellation of the run is observed
 *   before the next step; a cancelled step stops the chain with that step's result (its `changed == false`; earlier
 *   steps' changes stay, because each completed step is a whole atomic operation).
 * - Like every function here it does not broadcast: the caller that owns a document decides when to announce the
 *   summed change, once.
 *
 * @param model      Model to transform; borrowed for the call.
 * @param operations Operations to apply, in order; borrowed, and each pointer stays valid for the call.
 * @param progress   Portion of the caller's scale this chain reports into, consumed; empty = unobserved.
 * @return The summed result; `ok == false` with the failing step's name in `message` when a step refused.
 */
MESHSTUDIO_KIT_API OperationResult
runOperations(vn::models::Model& model, std::span<const Operation* const> operations, vn::progress::ProgressRange progress);

/**
 * @brief Applies operations to a model in order with no progress reporting and no cancellation.
 *
 * @param model      Model to transform; borrowed for the call.
 * @param operations Operations to apply, in order.
 * @return The summed result; `ok == false` with the failing step's name in `message` when a step refused.
 */
MESHSTUDIO_KIT_API OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations);

/**
 * @brief Resolves the format a conversion writes: `options.format`, else the output path's extension.
 *
 * @details
 * - This is the ONE implementation of the rule; `convert()` and the CLI action that reports the result call it, so the
 *   format a run writes and the format it names cannot disagree (G1).
 * - `MeshFormat::Unknown` means neither the option nor the extension names a format this build writes.
 *
 * @param options File job options; only `output` and `format` are read.
 * @return The format to write, or `MeshFormat::Unknown`.
 */
MESHSTUDIO_KIT_API vn::meshio::MeshFormat resolveFormat(const MeshFileOptions& options);

/**
 * @brief The headless one-shot conversion: load a file and write it in another format.
 *
 * @details
 * - This is the standalone CLI `convert` action's orchestration. It is the batch composition of `loadModel()` and
 *   `exportModel()`; the document commands call the same functions on the current document instead, so the
 *   conversion has one implementation and the batch path is not a second algorithm.
 * - Conversion is format and encoding only. Processing (`simplify()`, `generateNormals()`) is a separate explicit
 *   operation and separate file actions; a caller that wants conversion plus processing composes `loadModel()`, the
 *   operations and `exportModel()` itself rather than extending convert's semantics.
 * - The run's progress is two bands: the load owns `[0, 0.9]` and the export owns the rest, closed after the write
 *   returns. Cancellation is observed through the same range, before the export and inside the loader.
 * - A run the caller stops writes nothing and answers `ok == false` with a message saying so. Unlike an in-place edit
 *   - whose stopped run leaves the model exactly as it was, which is a vacuous success - the postcondition here IS the
 *   written file, so a stopped run cannot claim one. The fact is read from the range's own cancellation and not from
 *   the message, so a caller holding the stop source tells a stop from a broken input without comparing prose.
 *
 * @param options  Input, output, format and encoding.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` when the file was written; otherwise the diagnostic naming what failed, or that the run was stopped.
 */
MESHSTUDIO_KIT_API OperationResult convert(const MeshFileOptions& options, vn::progress::ProgressRange progress);

/**
 * @brief The headless conversion with no progress reporting and no cancellation.
 *
 * @param options Input, output, format and encoding.
 * @return `ok` on success; otherwise the diagnostic naming what failed.
 */
MESHSTUDIO_KIT_API OperationResult convert(const MeshFileOptions& options);

/**
 * @brief The headless one-shot simplification: load a file, simplify its meshes and write the result in another format.
 *
 * @details
 * - This is the standalone CLI `simplify` action's orchestration: `loadModel()`, `simplify()` and `exportModel()` in
 *   that order, so the file action and the session command leave the same geometry.
 * - Progress is three bands when the operation runs: the load owns `[0, 0.1]`, simplification owns `[0.1, 0.9]`, and
 *   the export owns the last `[0.9, 1.0]`, closed after the write returns; cancellation is observed through the same
 *   range.
 * - A stopped run writes nothing and answers `ok == false` with the cancellation message.
 *
 * @param file     Input, output, format and encoding.
 * @param options  Simplification ratio; the ratio contract is `simplify()`'s own.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` when the file was written; otherwise the diagnostic naming what failed or that the run was stopped.
 */
MESHSTUDIO_KIT_API OperationResult simplifyFile(const MeshFileOptions& file, const SimplifyOptions& options,
                                                vn::progress::ProgressRange progress);

/**
 * @brief The headless simplification with no progress reporting and no cancellation.
 *
 * @param file    Input, output, format and encoding.
 * @param options Simplification ratio.
 * @return `ok` on success; otherwise the diagnostic naming what failed.
 */
MESHSTUDIO_KIT_API OperationResult simplifyFile(const MeshFileOptions& file, const SimplifyOptions& options);

/**
 * @brief The headless one-shot normal generation: load a file, author normals and write the result in another format.
 *
 * @details
 * - This is the standalone CLI `generate-normals` action's orchestration: `loadModel()`, `generateNormals()` and
 *   `exportModel()` in that order, so the file action and the session command leave the same normal channel.
 * - Progress is three bands when the operation runs: the load owns `[0, 0.1]`, normal generation owns `[0.1, 0.9]`,
 *   and the export owns the last `[0.9, 1.0]`, closed after the write returns; cancellation is observed through the
 *   same range.
 * - A stopped run writes nothing and answers `ok == false` with the cancellation message.
 *
 * @param file     Input, output, format and encoding.
 * @param options  Smooth or flat normals.
 * @param progress Portion of the caller's scale this run reports into, consumed; empty = unobserved.
 * @return `ok` when the file was written; otherwise the diagnostic naming what failed or that the run was stopped.
 */
MESHSTUDIO_KIT_API OperationResult generateNormalsFile(const MeshFileOptions& file, const GenerateNormalsOptions& options,
                                                        vn::progress::ProgressRange progress);

/**
 * @brief The headless normal generation with no progress reporting and no cancellation.
 *
 * @param file    Input, output, format and encoding.
 * @param options Smooth or flat normals.
 * @return `ok` on success; otherwise the diagnostic naming what failed.
 */
MESHSTUDIO_KIT_API OperationResult generateNormalsFile(const MeshFileOptions& file,
                                                        const GenerateNormalsOptions& options);

} // namespace meshstudio::kit

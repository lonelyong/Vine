#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/io/IoError.hpp>
#include <vine/meshio/MeshExporter.hpp>
#include <vine/meshio/MeshFormat.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/models/Model.hpp>

namespace vn::meshstudio::ops
{

/**
 * @brief What one in-memory operation produced.
 *
 * @details
 * - `implemented` is false for an operation this build DECLARES but has not built yet: the command layer
 *   answers `NotApplicable` with `message` instead of pretending the request failed, so the skeleton is
 *   visible in `--list-commands` and the GUI without lying about a working feature.
 * - `message` is a diagnostic (English, never translated): the CLI prints it and the GUI shows it.
 */
struct OperationResult
{
    bool      ok{ false };
    bool      implemented{ true };
    vn::String message;
};

/**
 * @brief Options for the headless one-shot conversion (the `convert` command).
 *
 * @details
 * - This is the only operation that still names files: it is the batch composition "load -> export" used
 *   when no document is open (a shell script, CI). The document commands act on an in-memory `Model`.
 */
struct ConvertOptions
{
    std::filesystem::path  input;
    std::filesystem::path  output;
    vn::meshio::MeshFormat format{ vn::meshio::MeshFormat::Unknown };
    bool                   text{ false };
};

/**
 * @brief Options for simplifying a model in memory.
 *
 * @details
 * - `ratio` is the fraction of triangles to KEEP, in (0, 1]; the operation is declared but not built yet,
 *   so the value is carried for the day it is.
 */
struct SimplifyOptions
{
    double ratio{ 0.5 };
};

/**
 * @brief Options for generating normals on a model in memory.
 *
 * @details
 * - `smooth` asks for one normal per shared vertex; a flat normal per face is the other choice. Declared,
 *   not built yet.
 */
struct NormalsOptions
{
    bool smooth{ true };
};

/**
 * @brief The loader options every operation uses.
 *
 * @details
 * - Scaling is DISABLED on purpose: an operation moves or transforms a model's geometry, so it must not
 *   change the coordinates the source stated. `ScaleMode::Auto` (the loader's default, built for robot
 *   packages) would rewrite a model's units as a side effect.
 *
 * @return Options with scaling disabled.
 */
inline vn::meshio::MeshLoader::Options loadOptions()
{
    vn::meshio::MeshLoader::Options options;
    options.scale_mode = vn::meshio::MeshLoader::ScaleMode::Disabled;
    return options;
}

/**
 * @brief Renders a path as the diagnostic text the operation results carry.
 *
 * @param path Path to render.
 * @return The path in the platform's local encoding, as a Vine string.
 */
inline vn::String pathText(const std::filesystem::path& path)
{
    return vn::String::fromLocal8Bit(path.string().c_str());
}

/**
 * @brief The output formats a user may name, in the enum's order.
 *
 * @details
 * - The spelling comes from `vn::meshio::formatName()`, so the `--format` choices and the exporter's own
 *   vocabulary cannot drift (`G1`). The enum is contiguous after `Unknown` by design; a value added to
 *   it appears here without a second list.
 *
 * @return One name per writable format.
 */
inline std::vector<vn::String> formatNames()
{
    std::vector<vn::String> names;
    const auto              last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        names.push_back(vn::String::fromUtf8(vn::meshio::formatName(format)));
    }
    return names;
}

/**
 * @brief Resolves a format name (the spelling `formatNames()` produces) to its enum value.
 *
 * @param name Name to resolve; matched case-sensitively against `vn::meshio::formatName()`.
 * @return The format, or `MeshFormat::Unknown` when the name is not one.
 */
inline vn::meshio::MeshFormat formatFromName(const vn::String& name)
{
    const auto last = static_cast<std::uint8_t>(vn::meshio::MeshFormat::ThreeMf);
    for (std::uint8_t value = 1; value <= last; ++value) {
        const auto format = static_cast<vn::meshio::MeshFormat>(value);
        if (name == vn::String::fromUtf8(vn::meshio::formatName(format))) {
            return format;
        }
    }
    return vn::meshio::MeshFormat::Unknown;
}

/**
 * @brief Reads a mesh file into an in-memory model, keeping its structure.
 *
 * @details
 * - The one loader the product uses: `MeshLoader::load()` with scaling disabled, so a read never rewrites
 *   a coordinate. The opened document and the headless `convert` command both go through here.
 *
 * @param input File to read; its extension selects the format.
 * @return The model, or the failure class (see `MeshLoader::load`).
 */
inline vn::io::Result<vn::intrusive_ptr<vn::models::Model>> loadModel(const std::filesystem::path& input)
{
    vn::meshio::MeshLoader loader(loadOptions());
    return loader.load(input);
}

/**
 * @brief Writes an in-memory model to a file in the chosen format.
 *
 * @details
 * - A `Model` carries no file name, so the format is stated here: the export REQUEST owns it, the document
 *   does not. The exporter applies its own flattening rule for a format that cannot carry transforms.
 *
 * @param model  Model to write.
 * @param output File to write; missing parent directories are created by the exporter.
 * @param format Target format.
 * @param text   Text variant for a format that offers both (STL, PLY, FBX).
 * @return IoError::Ok on success, otherwise the exporter's failure class.
 */
inline vn::io::IoError exportModel(const vn::models::Model&      model,
                                   const std::filesystem::path& output,
                                   vn::meshio::MeshFormat       format,
                                   bool                         text)
{
    vn::meshio::MeshExporter::Options options;
    options.encoding = text ? vn::meshio::MeshExporter::Encoding::Text : vn::meshio::MeshExporter::Encoding::Binary;
    vn::meshio::MeshExporter exporter(options);
    return exporter.exportAs(model, format, output);
}

/**
 * @brief The headless one-shot conversion: load a file and write it back in another format.
 *
 * @details
 * - This is the `convert` command's body. It is the batch composition of `loadModel()` and `exportModel()`;
 *   the document commands call the same two functions on the current document instead, so the conversion
 *   has one implementation and the batch path is not a second algorithm.
 *
 * @param options Input, output, format and encoding.
 * @return `ok` on success; otherwise the diagnostic naming what failed.
 */
inline OperationResult convert(const ConvertOptions& options)
{
    OperationResult result;
    if (options.input.empty() || options.output.empty()) {
        result.message = vn::String(u8"convert needs both an input and an output path");
        return result;
    }

    const vn::meshio::MeshFormat format =
        options.format != vn::meshio::MeshFormat::Unknown ? options.format : vn::meshio::formatFromPath(options.output);
    if (format == vn::meshio::MeshFormat::Unknown) {
        result.message = vn::String(u8"no mesh format is named by the output path; pass --format");
        return result;
    }

    auto loaded = loadModel(options.input);
    if (!loaded) {
        result.message = vn::String(u8"could not read ") + pathText(options.input) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return result;
    }

    const vn::io::IoError error = exportModel(*loaded.value(), options.output, format, options.text);
    if (error != vn::io::IoError::Ok) {
        result.message = vn::String(u8"could not write ") + pathText(options.output) + vn::String(u8" (") +
                         vn::String::fromUtf8(vn::io::ioErrorName(error)) + vn::String(u8")");
        return result;
    }

    result.ok = true;
    return result;
}

/**
 * @brief Simplifies a model in memory (declared, not implemented yet).
 *
 * @details
 * - The skeleton exists so the command, its parameters and its place in both front ends are settled before
 *   the algorithm is; the body answers `implemented == false`, and the command reports `NotApplicable`.
 * - The intended contract: reduce the triangle count of @p model towards `ratio`, in place; the caller
 *   announces the change on its document once the operation returns `ok`.
 *
 * @param model   Model to transform; untouched while the operation is not implemented.
 * @param options Target triangle ratio.
 * @return `implemented == false` with a diagnostic.
 */
inline OperationResult simplify(vn::models::Model& model, const SimplifyOptions& options)
{
    (void)model;
    (void)options;
    OperationResult result;
    result.implemented = false;
    result.message     = vn::String(u8"mesh simplification is declared but not implemented yet");
    return result;
}

/**
 * @brief Authors a normal channel on a model in memory (declared, not implemented yet).
 *
 * @details
 * - The skeleton exists so the command, its parameters and its place in both front ends are settled before
 *   the algorithm is; the body answers `implemented == false`, and the command reports `NotApplicable`.
 * - The intended contract: add normals to @p model (`smooth` across shared vertices, or flat per face), in
 *   place; the caller announces the change on its document once the operation returns `ok`.
 *
 * @param model   Model to transform; untouched while the operation is not implemented.
 * @param options Smoothing choice.
 * @return `implemented == false` with a diagnostic.
 */
inline OperationResult generateNormals(vn::models::Model& model, const NormalsOptions& options)
{
    (void)model;
    (void)options;
    OperationResult result;
    result.implemented = false;
    result.message     = vn::String(u8"normal generation is declared but not implemented yet");
    return result;
}

} // namespace vn::meshstudio::ops

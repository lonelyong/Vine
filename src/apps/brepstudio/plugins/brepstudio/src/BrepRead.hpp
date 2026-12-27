#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/progress/ProgressRange.hpp>

#include "BrepDisplayOptions.hpp"

namespace brepstudio
{

/**
 * @brief Reads one `file` source into the kit's `brep` document payload.
 *
 * @details
 * - This is the single format-`read` implementation for STEP, IGES and BREP formats. A non-file source is refused
 *   before a reader is resolved; a failed read logs the kit's diagnostic and returns null so DocumentManager reports
 *   that no format accepted the source. The payload carries the exact options used for its projection so the opener
 *   and later edit/reload paths keep the same tessellation precision.
 *
 * @param source     Document source to read.
 * @param options    Display tessellation options.
 * @param progress   Portion of the caller's progress scale, consumed by the call.
 * @return The kit payload, or null when the source is not a readable file or produced no model.
 */
inline std::unique_ptr<vn::Object> readBrepFormatPayload(const vn::appfw::DocumentSource& source,
                                                         const vn::brep::TessellationOptions& options,
                                                         vn::progress::ProgressRange progress)
{
    if (!vn::appfw::isFileSource(source)) {
        VN_LOGW("brepstudio: a B-rep format reads file: sources only");
        return nullptr;
    }
    brepstudio::kit::BrepFileReadResult read =
      brepstudio::kit::readBrepFile(vn::appfw::fileSourcePath(source), options, std::move(progress));
    if (!read.ok()) {
        VN_LOGW("brepstudio: {}", read.reason.as_std_str());
        return nullptr;
    }

    auto payload                  = std::make_unique<brepstudio::kit::BrepDocumentPayload>();
    payload->display_name         = std::move(read.display_name);
    payload->assembly             = std::move(read.assembly);
    payload->display              = std::move(read.display);
    payload->tessellation_options = options;
    return payload;
}

/**
 * @brief Writes one B-rep content payload to a file source through the product's format contract.
 *
 * @details
 * - The payload is the same `BrepDocumentPayload` the opener accepts; only its immutable assembly snapshot is written.
 *   A non-file source, a payload without an assembly or a writer refusal returns false and logs the error.
 *
 * @param content Content payload supplied by the document type; borrowed.
 * @param source  Target document source; must be a file source.
 * @param format  B-rep format the registered format writes.
 * @return true when the source now holds the written assembly; false otherwise.
 */
inline bool writeBrepFormatPayload(const vn::Object& content, const vn::appfw::DocumentSource& source,
                                   const vn::brepio::BrepFormat format)
{
    if (!vn::appfw::isFileSource(source)) {
        VN_LOGW("brepstudio: a B-rep format writes file: sources only");
        return false;
    }
    const auto* payload = vn::obj_cast<brepstudio::kit::BrepDocumentPayload>(&content);
    if (payload == nullptr || payload->assembly == nullptr) {
        VN_LOGW("brepstudio: the document content holds no B-rep source to write");
        return false;
    }
    const vn::io::IoError error =
      vn::brepio::BrepExporter().exportAssembly(*payload->assembly, format, vn::appfw::fileSourcePath(source));
    if (error != vn::io::IoError::Ok) {
        VN_LOGW("brepstudio: writing {} failed: {}", vn::brepio::formatName(format), vn::io::ioErrorName(error));
        return false;
    }
    return true;
}

/**
 * @brief Builds the format registrations of the `brep` document type.
 *
 * @details
 * - One registration per B-rep format (`step`, `iges`, `brep`), all bound to the same read function and display read
 *   parameters. Each declares `deflection` / `angle` read parameters, a `read_defaults` provider reading the product
 *   configuration on the application thread, and a `read` callback that uses only the canonical read values (never
 *   config). `step` also registers the source writer (shared assembly/part definitions, names, occurrences and body
 *   shapes); `iges` and `brep` stay readable-only because their single-shape writer cannot carry the edited product
 *   graph. A build without the backend registers none, matching `BrepLoader::supportedExtensions()` so the file
 *   picker never offers a file this build would refuse.
 *
 * @param type_id Document type id the formats belong to.
 * @param config  Configuration manager read for the runtime read defaults; borrowed and must outlive the registered
 *                format readers; null answers the tessellation defaults.
 * @return The format registrations to hand to `DocumentManager::registerFormat()`.
 */
inline std::vector<vn::appfw::DocumentFormatRegistration> brepFormatRegistrations(
  const vn::String& type_id, const vn::appfw::ConfigManager* config)
{
    std::vector<vn::appfw::DocumentFormatRegistration> formats;
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        return formats;
    }

    const auto make_format = [&](const char8_t* name, std::vector<vn::String> extensions,
                                 const bool writable) {
        vn::appfw::DocumentFormatRegistration format;
        format.type_id         = type_id;
        format.name            = name;
        format.extensions      = std::move(extensions);
        format.read_parameters = brepReadParameters();
        format.read_defaults   = [config] { return brepReadDefaults(config); };
        format.read            = [](const vn::appfw::DocumentSource& source,
                         const vn::appfw::CommandArguments& read_values,
                         vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
            return readBrepFormatPayload(source, brepTessellationOptions(read_values), std::move(progress));
        };
        if (writable) {
            format.write = [](const vn::Object& content, const vn::appfw::DocumentSource& source) -> bool {
                return writeBrepFormatPayload(content, source, vn::brepio::BrepFormat::Step);
            };
        }
        return format;
    };

    formats.push_back(make_format(u8"step", { vn::String(u8"stp"), vn::String(u8"step") }, true));
    formats.push_back(make_format(u8"iges", { vn::String(u8"igs"), vn::String(u8"iges") }, false));
    formats.push_back(make_format(u8"brep", { vn::String(u8"brep") }, false));
    return formats;
}

} // namespace brepstudio

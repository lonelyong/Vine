#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <brepstudio/kit/BrepDocumentPayload.hpp>
#include <brepstudio/kit/Operations.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/brep/Tessellation.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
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
 *   that no format accepted the source.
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

    auto payload          = std::make_unique<brepstudio::kit::BrepDocumentPayload>();
    payload->display_name = std::move(read.display_name);
    payload->assembly     = std::move(read.assembly);
    payload->display      = std::move(read.display);
    return payload;
}

/**
 * @brief Builds the readable format registrations of the `brep` document type.
 *
 * @details
 * - One registration per B-rep format (`step`, `iges`, `brep`), all bound to the same read function and display
 *   options. A build without the backend registers none, matching `BrepLoader::supportedExtensions()` so the file
 *   picker never offers a file this build would refuse.
 *
 * @param type_id Document type id the formats belong to.
 * @param options Display tessellation options captured by each reader.
 * @return The format registrations to hand to `DocumentManager::registerFormat()`.
 */
inline std::vector<vn::appfw::DocumentFormatRegistration> brepFormatRegistrations(
  const vn::String& type_id, const vn::brep::TessellationOptions& options)
{
    std::vector<vn::appfw::DocumentFormatRegistration> formats;
    if (vn::brepio::BrepLoader::supportedExtensions().empty()) {
        return formats;
    }

    const auto make_format = [&](const char8_t* name, std::vector<vn::String> extensions) {
        vn::appfw::DocumentFormatRegistration format;
        format.type_id    = type_id;
        format.name       = name;
        format.extensions = std::move(extensions);
        format.read       = [options](const vn::appfw::DocumentSource& source,
                                vn::progress::ProgressRange progress) -> std::unique_ptr<vn::Object> {
            return readBrepFormatPayload(source, options, std::move(progress));
        };
        return format;
    };

    formats.push_back(make_format(u8"step", { vn::String(u8"stp"), vn::String(u8"step") }));
    formats.push_back(make_format(u8"iges", { vn::String(u8"igs"), vn::String(u8"iges") }));
    formats.push_back(make_format(u8"brep", { vn::String(u8"brep") }));
    return formats;
}

} // namespace brepstudio

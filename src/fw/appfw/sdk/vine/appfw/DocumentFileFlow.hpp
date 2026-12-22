#pragma once

#include "appfw_global.hpp"

#include <filesystem>
#include <optional>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The `file` scheme's flow over a document type's registered formats: prompts, suffix selection and mapping.
 *
 * @details
 * - THE FILE SCHEME'S ONE RESOLVER: the open flow, the save-as flow, the Open page, the Recent page and a product's
 *   close question ask this type instead of walking `DocumentManager::formats()` themselves (`G1`, `G5`). Every ask
 *   reads the registry at call time, so a format registered later is offered by the next call (`G9`).
 * - It is a rule over the registry, not an object with state: a static function set beside the `file` scheme's
 *   `fileSource()` / `fileSourcePath()` / `isFileSource()` helpers (`appfw-document-model.md` 2.8, 2.12).
 * - Only the `file` scheme is resolved here: a non-`file` source answers std::nullopt from `readerForSource()`, and
 *   the code that owns another scheme reaches its format through `DocumentManager::openFormat()` (`N15`).
 */
struct VN_APPFW_API DocumentFileFlow {
    /**
     * @brief The open prompt's named filters: one per readable format with a file suffix, in registration order.
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @return The filters; empty when no readable format of the type declares a file suffix (no file open flow).
     */
    static std::vector<UserIO::FileFilter> openFilters(const DocumentManager& documents, const String& type_id);

    /**
     * @brief The save-as prompt's named filters: writable formats with a file suffix, the recorded format first.
     *
     * @param documents       Manager whose format registry is read.
     * @param type_id         Id of the document type.
     * @param recorded_format Name of the document's recorded format; empty for a created or payload-built document.
     * @return The filters; empty when no writable format of the type declares a file suffix.
     */
    static std::vector<UserIO::FileFilter> saveFilters(const DocumentManager& documents, const String& type_id,
                                                       const String& recorded_format);

    /**
     * @brief Resolves a source to the readable format its path's suffix names.
     *
     * @details
     * - A `file` source is resolved by its path suffix through `DocumentManager::readerForExtension()`; a non-`file`
     *   scheme, a path with no suffix and a suffix no readable format claims all answer std::nullopt.
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @param source    Source to resolve.
     * @return The readable codec value, or std::nullopt when the file flow cannot open the source.
     */
    static std::optional<DocumentFormatReader> readerForSource(const DocumentManager& documents, const String& type_id,
                                                               const DocumentSource& source);

    /**
     * @brief Resolves a picked save path to the writable format its suffix names.
     *
     * @details
     * - The path's suffix is the one selector: `DocumentManager::formatForExtension()` must name a format of the
     *   type that can write; a suffix no writable format claims (including none) answers std::nullopt.
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @param path      Path a save-as picked.
     * @return The writable format, or std::nullopt when no writable format claims the path's suffix.
     */
    static std::optional<DocumentFormatInfo> writableFormatForPath(const DocumentManager& documents,
                                                                   const String&                type_id,
                                                                   const std::filesystem::path& path);

    /**
     * @brief The suffix of a path, including its leading dot.
     *
     * @param path Path to inspect.
     * @return The suffix (".stl"), or an empty string when the file name carries none.
     */
    static String suffixOf(const std::filesystem::path& path);

    /**
     * @brief The readable formats' suffixes joined for a refusal sentence (".stl, .obj").
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @return The suffixes in registration order; empty when no readable format declares one.
     */
    static String readableSuffixText(const DocumentManager& documents, const String& type_id);

    /**
     * @brief The writable formats' suffixes joined for a refusal sentence (".stl, .obj").
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @return The suffixes in registration order; empty when no writable format declares one.
     */
    static String writableSuffixText(const DocumentManager& documents, const String& type_id);
};

VN_APPFW_NS_END

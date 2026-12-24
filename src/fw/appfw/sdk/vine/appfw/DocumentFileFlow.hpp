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
 * @brief The `file` scheme's flow over the registered formats: prompts, suffix selection and mapping.
 *
 * @details
 * - THE FILE SCHEME'S ONE RESOLVER: the open flow, the save-as flow, the Open page, the Recent page, a product's close
 *   question and the reloaders ask this type instead of walking `DocumentManager::formats()` themselves (`G1`, `G5`).
 *   Every ask reads the registry at call time, so a format registered later is offered by the next call (`G9`).
 * - TWO SCOPES, ONE RULE: the app-wide functions (`openFilters(documents)`, `readerForSource(documents, source)`,
 *   `readableSuffixText(documents)`) are the file-first open door - the suffix names the one format (and its type)
 *   app-wide, because registration refuses a suffix another type claims; the type-scoped overloads (and the
 *   named-format filter overload) are for a caller that already knows the type (the save-as selector, an explicit
 *   `type`, the Recent page's reopen, a reload through the recorded format).
 * - A suffix is a hint of the FILE MEDIUM only, never a format's identity: a format declared without one is absent
 *   from every list here and is reached by its name (`DocumentManager::readerForFormat()` / `openFormat()`), which
 *   is how an in-memory or non-file source is opened.
 * - ONE OPEN REQUEST, ONE RESOLVER: `readerForOpen(documents, source, type_id, format)` states the whole selection
 *   ladder once - a named format first (any scheme, suffix not read), otherwise a `file` source's suffix (within the
 *   named type, or app-wide) - so the shell's open flow and the Recent page cannot disagree about what opens a source
 *   (`appfw-document-model.md` 2.12, `C16`).
 * - It is a rule over the registry, not an object with state: a static function set beside the `file` scheme's
 *   `fileSource()` / `fileSourcePath()` / `isFileSource()` helpers (`appfw-document-model.md` 2.8, 2.12).
 * - Only the `file` scheme is resolved here: a non-`file` source answers std::nullopt from `readerForSource()`, and
 *   the code that owns another scheme reaches its format through `DocumentManager::openFormat()` (`N15`).
 */
struct VN_APPFW_API DocumentFileFlow {
    /**
     * @brief The file-first open prompt's named filters across EVERY registered type: one per readable format with a
     *        file suffix.
     *
     * @details
     * - The file-first open door: the picked file's suffix names the one format that claims it
     *   (`formatForExtension()`), so the prompt offers every type's readable file formats in one list. Types are
     *   walked in registry order (by type id) and each type's formats in registration order.
     *
     * @param documents Manager whose format registry is read.
     * @return The filters; empty when no readable format of any type declares a file suffix (no file open flow).
     */
    static std::vector<UserIO::FileFilter> openFilters(const DocumentManager& documents);

    /**
     * @brief The open prompt's named filters for one type: one per readable format with a file suffix, in
     *        registration order.
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @return The filters; empty when no readable format of the type declares a file suffix (no file open flow).
     */
    static std::vector<UserIO::FileFilter> openFilters(const DocumentManager& documents, const String& type_id);

    /**
     * @brief The open prompt's named filters for one NAMED readable format of a type: its own suffix hints only.
     *
     * @details
     * - The named-format scope of the open flow (`readerForOpen()`'s first rung): the picker offers the named format's
     *   suffixes and nothing else; an unknown, non-readable or suffix-less format answers empty (the picker then keeps
     *   its own all-files default).
     *
     * @param documents Manager whose format registry is read.
     * @param type_id   Id of the document type.
     * @param format    Name of the format within the type.
     * @return One filter when the readable format declares a file suffix; otherwise empty.
     */
    static std::vector<UserIO::FileFilter> openFilters(const DocumentManager& documents, const String& type_id,
                                                       const String& format);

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
     * @brief Resolves a source to the readable format its path's suffix names, across EVERY registered type.
     *
     * @details
     * - The file-first open selector: a `file` source is resolved by its path suffix through the app-wide
     *   `DocumentManager::readerForExtension()`; a non-`file` scheme, a path with no suffix and a suffix no readable
     *   format claims all answer std::nullopt.
     *
     * @param documents Manager whose format registry is read.
     * @param source    Source to resolve.
     * @return The readable codec value (carrying the type id it belongs to), or std::nullopt.
     */
    static std::optional<DocumentFormatReader> readerForSource(const DocumentManager& documents,
                                                               const DocumentSource& source);

    /**
     * @brief Resolves a source to the readable format its path's suffix names within one type.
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
     * @brief Resolves one open request to the readable format that opens it: a named format first, else the file
     *        suffix.
     *
     * @details
     * - THE OPEN FLOW'S ONE RESOLUTION RULE, shared by the shell's `open_document` and the Recent page:
     *   1. a non-empty `format` names the codec within `type_id` (the suffix is not read and the source's scheme is
     *      the format's `read` to judge - an in-memory or non-`file` source, or a suffix-less format);
     *   2. otherwise a `file` source's path suffix selects the format, within `type_id` when it is named and across
     *      every registered type when it is empty (suffix uniqueness makes the app-wide answer unambiguous).
     * - A named `format` without a `type_id` resolves to nothing: a format name is unique within its type only. A
     *   recorded format that no longer answers a readable codec does NOT fall back to the suffix - the recorded
     *   format is how the document was opened, so substituting another codec would be a different request.
     *
     * @param documents Manager whose format registry is read.
     * @param source    Source the open request names.
     * @param type_id   Document type id when the caller named one; empty leaves the choice to the file suffix.
     * @param format    Format name when the caller named one; empty leaves the choice to the file suffix.
     * @return The readable codec value, or std::nullopt when no readable format answers the request.
     */
    static std::optional<DocumentFormatReader> readerForOpen(const DocumentManager& documents,
                                                             const DocumentSource& source, const String& type_id,
                                                             const String& format);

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
     * @brief The readable formats' suffixes joined for a refusal sentence (".stl, .obj") across EVERY registered type.
     *
     * @param documents Manager whose format registry is read.
     * @return The suffixes in registry order (type id, then registration order); empty when none is declared.
     */
    static String readableSuffixText(const DocumentManager& documents);

    /**
     * @brief The readable formats' suffixes joined for a refusal sentence (".stl, .obj") within one type.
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

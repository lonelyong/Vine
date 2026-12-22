#pragma once

#include <filesystem>
#include <optional>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

namespace vn::app_shell
{

/**
 * @brief The shell's file flow: the one reader of the `file` scheme for the open and save flows and the pages.
 *
 * @details
 * - Asks DocumentManager::formats(type_id) at CALL TIME - never a static suffix list on a command or on a type
 *   (`appfw-document-model.md` 2.12, C15). A format registered after the pages were built is offered by the next ask.
 * - openFilters(): one FileFilter { label = format name, extensions = format extensions } per readable format that
 *   has a file suffix, in registration order; empty means the type has no file open flow.
 * - readerForSource(): a `file` source's path suffix -> readerForExtension(); nullopt for a non-`file` scheme, a
 *   path with no suffix or a suffix no readable format claims.
 * - saveFilters(): the type's writable formats with a file suffix, the recorded format first when it is one of them.
 *
 * A struct of static functions: the flow is a rule over the registry, not an object with state.
 */
struct DocumentFileFlow {
    /**
     * @brief The open prompt's named filters: one per readable format with a file suffix, in registration order.
     *
     * @param documents Document manager the type's formats are read from.
     * @param type_id   Id of the document type.
     * @return The filters; empty when the type has no readable format with a file suffix (no file open flow).
     */
    static std::vector<vn::appfw::UserIO::FileFilter> openFilters(const vn::appfw::DocumentManager& documents,
                                                                  const vn::String&                    type_id);

    /**
     * @brief Resolves a source to the readable format its path's suffix names.
     *
     * @details
     * - A `file` source is resolved by its path suffix through `DocumentManager::readerForExtension()`; a non-`file`
     *   scheme, a path with no suffix and a suffix no readable format claims all answer std::nullopt (`N15`).
     *
     * @param documents Document manager the type's formats are read from.
     * @param type_id   Id of the document type.
     * @param source    Source to resolve.
     * @return The readable codec value, or std::nullopt when this flow cannot open the source.
     */
    static std::optional<vn::appfw::DocumentFormatReader> readerForSource(const vn::appfw::DocumentManager& documents,
                                                                          const vn::String&                    type_id,
                                                                          const vn::appfw::DocumentSource&     source);

    /**
     * @brief The save-as prompt's named filters: writable formats with a file suffix, the recorded format first.
     *
     * @param documents       Document manager the type's formats are read from.
     * @param type_id         Id of the document type.
     * @param recorded_format Name of the document's recorded format; empty for a created or payload-built document.
     * @return The filters; empty when the type has no writable format with a file suffix.
     */
    static std::vector<vn::appfw::UserIO::FileFilter> saveFilters(const vn::appfw::DocumentManager& documents,
                                                                  const vn::String&                    type_id,
                                                                  const vn::String&                    recorded_format);

    /**
     * @brief The suffix of a picked path, including its leading dot.
     *
     * @param path Path to inspect.
     * @return The suffix (".stl"), or an empty string when the file name carries none.
     */
    static vn::String suffixOf(const std::filesystem::path& path);

    /**
     * @brief The readable formats' suffixes joined for a refusal sentence (".stl, .obj").
     *
     * @param documents Document manager the type's formats are read from.
     * @param type_id   Id of the document type.
     * @return The suffixes in registration order; empty when no readable format declares one.
     */
    static vn::String readableSuffixes(const vn::appfw::DocumentManager& documents, const vn::String& type_id);

    /**
     * @brief The writable formats' suffixes joined for a refusal sentence (".stl, .obj").
     *
     * @param documents Document manager the type's formats are read from.
     * @param type_id   Id of the document type.
     * @return The suffixes in registration order; empty when no writable format declares one.
     */
    static vn::String writableSuffixes(const vn::appfw::DocumentManager& documents, const vn::String& type_id);
};

} // namespace vn::app_shell

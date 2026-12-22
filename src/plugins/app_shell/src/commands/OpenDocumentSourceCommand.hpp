#pragma once

#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief The one open flow of every document type that has a file open flow: takes or asks for a source and opens it
 *        through the type's registered format.
 *
 * @details
 * - Declares `type` (required String) and `input` (optional Source). With no `input` it asks through
 *   `UserIO::askSourceAsync()` with the type's readable formats as named filters (`DocumentFileFlow::openFilters()`);
 *   with `input` it uses that source as it is.
 * - The source's format is `DocumentFileFlow::readerForSource()`: a `file` source opens as the readable format of its
 *   path's suffix, with no format prompt. A type with no readable format having a file suffix, a non-`file` scheme, a
 *   file name with no suffix and a suffix no readable format claims are each refused with a sentence
 *   (`appfw-document-model.md` 2.12, C16).
 * - LongRunning: the format's `read` runs on a worker (the reader value answers a payload), and `openFormatPayload()`
 *   plus `setCurrent()` run back on the application thread. A cancelled run leaves the open set unchanged.
 * - Outputs `document` (the title) and `type` (the type id), like the product open commands it replaces.
 */
class OpenDocumentSourceCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(OpenDocumentSourceCommand, u8"open_document_source")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Open a document of the given type from a source");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    /**
     * @brief Declares the document type and the optional source.
     *
     * @return One default parameter set with `type` (required String) and `input` (optional Source).
     */
    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Declares the document's title and type id as the command's outputs.
     *
     * @return The `document` and `type` String outputs.
     */
    std::vector<vn::appfw::CommandOutput> outputs() const override;

    /**
     * @brief Resolves the source, reads it on a worker through the type's format and installs the document.
     *
     * @param context Execution context; its arguments carry the type and optional input, its application the document
     *                manager and UserIO, its progress the two-stage scale.
     * @return Success with the `document` / `type` outputs; Cancelled when no source was given or the run was stopped;
     *         Failed with the refusal sentence otherwise.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::app_shell

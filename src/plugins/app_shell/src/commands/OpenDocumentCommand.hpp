#pragma once

#include <vector>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::app_shell
{

/**
 * @brief The one open flow: takes or asks for a source and opens it through a registered format of a document type.
 *
 * @details
 * - Declares `type` (optional String), `input` (optional Source) and `format` (optional String, named only). With no
 *   `input` it asks through `UserIO::askSourceAsync()` with the filters the chosen scope offers; with `input` it uses
 *   that source as it is.
 * - HOW THE FORMAT IS CHOSEN (one selector, never a guess):
 *   1. `format` names the codec (together with `type`, because a format name is unique within its type): the suffix
 *      is not read and the source's scheme is handed to the format's `read`, which accepts or refuses it. This is the
 *      door for a source with no file suffix - an in-memory or other non-`file` source - and for a suffix-less
 *      format.
 *   2. Otherwise a `file` source's suffix selects the format: within `type` when it was named, or across every
 *      registered type when it was not (app-wide suffix uniqueness makes that answer unambiguous -
 *      `DocumentFileFlow::readerForOpen()`). A non-`file` scheme, a file name with no suffix and a suffix no
 *      readable format claims are each refused with a sentence (`appfw-document-model.md` 2.12, C16).
 * - The format's `read` is the party that accepts or refuses a source's scheme, and `open_document` passes the source
 *   as it is (`N15`). A payload already in memory (no source, no format) is opened through
 *   `DocumentManager::open(payload)` by the code that owns it, not through this command.
 * - Read parameters (`appfw-format-read-parameters.md`): after the source and format resolve, the command prepares
 *   the format's read-parameter declaration. An interactive host asks through `UserIO::readInputAsync()` (the
 *   generated parameter form, empty command name so the shell's file-picker form is not reused); cancellation cancels
 *   the open. Non-interactive hosts resolve defaults without prompting. Canonical values reach the worker read.
 * - LongRunning: the format's `read` runs on a worker (the reader value answers a payload), and `openFormatPayload()`
 *   plus `setCurrent()` run back on the application thread. A cancelled run leaves the open set unchanged.
 * - Outputs `document` (the title) and `type` (the type id), like the product open commands it replaces.
 */
class OpenDocumentCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(OpenDocumentCommand, u8"open_document")

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Document");
    }

    String description() const override
    {
        return vn::appfw::translate("app_shell", "Open a document from a source");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::LongRunning;
    }

    /**
     * @brief Declares the optional document type, source and format.
     *
     * @return One default parameter set with `type` (optional String), `input` (optional Source) and `format`
     *         (optional String, named only).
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

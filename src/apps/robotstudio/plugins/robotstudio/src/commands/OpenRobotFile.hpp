#pragma once

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/CommandProgress.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

namespace robotstudio::detail
{

/**
 * @brief The sentences one robot file opener says.
 *
 * @details
 * - A COMMAND OWNS ITS WORDS, the recipe owns the flow: each opener states these at its call site with literal
 *   `translate()` arguments, so `lupdate` keeps extracting them and a third format is a new call, not a branch in
 *   this helper (`G1`).
 */
struct OpenFileWords {
    /// The refusal for an invocation with no `input`; the command's own name is part of the sentence.
    vn::String missing_input;
    /// The operation's label, e.g. "Opening the device".
    vn::String reading;
    /// What to say when the read failed without a reason of its own.
    vn::String unreadable;
    /// The install stage's label, e.g. "Building the scene".
    vn::String building;
    /// What to say when the read produced content the opener could not turn into a document.
    vn::String not_opened;
};

/**
 * @brief A read answer that states why it produced nothing (the kit's two read results).
 */
template <typename Read>
concept ReadWithReason = requires(const Read& read) { read.reason; };

/**
 * @brief The one `input:file` parameter set a robot file opener declares.
 *
 * @details
 * - The declarations of `open_device` and `open_scene` differed only in their words and their extension list; a copy
 *   of the shape is a place for the two to drift (`G6`). The command still owns the words.
 *
 * @param description       The parameter set's description (the command's own description).
 * @param input_description What the `input` parameter means, in the caller's words.
 * @param extensions        The file extensions the picker offers, without the dot.
 * @return A default parameter set carrying one required `File` parameter named `input` at position 0.
 */
[[nodiscard]] inline vn::appfw::CommandParameterSet fileInputParameterSet(const vn::String& description,
                                                                         const vn::String& input_description,
                                                                         const std::vector<vn::String>& extensions)
{
    vn::appfw::CommandParameter input;
    input.name        = u8"input";
    input.kind        = vn::appfw::CommandParameterKind::File;
    input.position    = 0;
    input.required    = true;
    input.description = input_description;
    input.extensions  = extensions;

    vn::appfw::CommandParameterSet set;
    set.is_default  = true;
    set.description = description;
    set.parameters  = { input };
    return set;
}

/**
 * @brief The one "open a robot file" recipe: read a file on a worker, then turn its content into a document.
 *
 * @details
 * - ONE FLOW, TWO FORMATS (`G5`): `open_device` and `open_scene` read different kit results and build different
 *   documents, but the part a user sees - the progress label, the worker hop, the cancellation, the error sentence,
 *   opening through the payload registry and selecting the document - is the same for both. Stating it twice made
 *   every later change (a cancellation check, a new stage, a different failure sentence) a two-file edit and a
 *   chance for the two commands to behave differently (`G6`).
 * - READING HAPPENS OFF THE APP THREAD: the read runs through `runOnWorker`, so a large package does not freeze the
 *   window; the payload is built and opened on the main thread, where a document may be created.
 * - THE PAYLOAD IS THE OPENER'S: `make_payload` returns null when the read produced nothing usable, and the answer
 *   then carries the read's own reason (a generic sentence only when it stated none). The payload's runtime type is
 *   what `DocumentManager::open()` resolves through the openers `installRobotStudioOpeners()` registered.
 *
 * @tparam Read           The kit's read result (`kit::DeviceReadResult` / `kit::WorkcellReadResult`).
 * @tparam ReadFunction   `(const std::filesystem::path&, vn::progress::ProgressRange) -> Read`.
 * @tparam PayloadFunction `(Read&, const std::filesystem::path&) -> std::unique_ptr<vn::Object>`; null refuses.
 *
 * @param context      The execution context; a null one answers `Failed` because no application can be resolved.
 * @param words        The command's sentences (see `OpenFileWords`).
 * @param read         The format's read call, run on a worker.
 * @param make_payload Builds the payload from the read content; the read's content is moved out of `Read&`.
 * @return `Success` with the document selected, or the refusal that stopped the flow.
 */
template <typename Read, typename ReadFunction, typename PayloadFunction>
vn::async::Task<vn::appfw::CommandResult> openRobotFile(vn::appfw::CommandExecutionContext* context, OpenFileWords words,
                                                        ReadFunction read, PayloadFunction make_payload)
{
    static_assert(ReadWithReason<Read>, "a robot file read answer states why it produced nothing");

    auto* app       = context != nullptr ? context->application() : nullptr;
    auto* documents = app != nullptr ? app->documentManager() : nullptr;
    if (documents == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("robotstudio", "The application is not ready"));
    }

    const std::optional<vn::String> input = context->arguments().value<vn::String>(u8"input");
    if (!input.has_value()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::InvalidArguments, std::move(words.missing_input));
    }

    const std::filesystem::path   path     = input->as_std_u8str();
    vn::appfw::OperationProgress  progress = context->progress();

    auto root  = vn::appfw::beginOperationProgress(progress, words.reading);
    auto stage = vn::appfw::workerStage(root);

    Read result;
    try {
        result = co_await vn::appfw::runOnWorker(
          progress, std::move(stage), words.reading, [read, path](vn::progress::ProgressRange read_progress) {
              return read(path, std::move(read_progress));
          });
    }
    catch (const std::exception& e) {
        VN_LOGE("robotstudio: reading a robot file threw on the worker: {}", e.what());
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, vn::String::fromUtf8(e.what()));
    }
    catch (...) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(words.unreadable));
    }

    co_await vn::appfw::MainThreadDispatcher::resumeOnMainThread();

    if (context->isCancelled()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Cancelled);
    }

    std::unique_ptr<vn::Object> payload = make_payload(result, path);
    if (payload == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           result.reason.empty() ? std::move(words.unreadable) : result.reason);
    }

    auto installing = vn::appfw::installStage(progress, root, words.building);

    vn::appfw::Document* document = documents->open(payload.get());
    if (document == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, std::move(words.not_opened));
    }

    documents->setCurrent(document);
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace robotstudio::detail

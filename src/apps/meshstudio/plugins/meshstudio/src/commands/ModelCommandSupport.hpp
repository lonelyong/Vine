#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/meshstudio/ModelDocument.hpp>

namespace vn::meshstudio
{

/**
 * @brief The execution's resolved target as a model document, or nullptr.
 *
 * @details
 * - A document command declares `document_types = { ModelDocument::kTypeId }`, so the dispatcher has already
 *   refused a context without a model document and this cast is the typed read of the same fact.
 * - nullptr therefore means the context was built by hand (a fixture) or the type registration drifted; the
 *   command answers `NotApplicable` with a diagnostic instead of dereferencing it.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The model document, or nullptr.
 */
inline ModelDocument* targetModel(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<ModelDocument*>(document);
}

} // namespace vn::meshstudio

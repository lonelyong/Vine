#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>

#include "BrepDocument.hpp"
#include "BrepRenderView.hpp"

namespace brepstudio
{

/**
 * @brief The execution's resolved target as a `BrepDocument`, or nullptr.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The B-rep document, or nullptr.
 */
inline BrepDocument* targetBrepDocument(vn::appfw::CommandExecutionContext* context)
{
    auto* document = context != nullptr ? context->target().document : nullptr;
    return dynamic_cast<BrepDocument*>(document);
}

/**
 * @brief The execution's resolved target view as a `BrepRenderView`, or nullptr.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The B-rep view, or nullptr.
 */
inline BrepRenderView* targetBrepView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? dynamic_cast<BrepRenderView*>(vn::appfw::gui::targetView(context->target())) : nullptr;
}

/**
 * @brief Standard refusal for a command that needs a B-rep document.
 *
 * @return `NotApplicable` with the product's no-document sentence.
 */
inline vn::appfw::CommandResult noBrepDocument()
{
    return vn::appfw::CommandResult(vn::appfw::CommandStatus::NotApplicable,
                                    vn::appfw::translate("brepstudio", "No B-rep document is open"));
}

} // namespace brepstudio

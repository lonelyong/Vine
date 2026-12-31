#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>

#include "MeshRenderView.hpp"

namespace meshstudio
{

/**
 * @brief Reads a resolved command target's presentation as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - The availability override (`Command::availability()`) receives the target without an execution context; this
 *   overload lets a command ask the same question before the click that its body asks at dispatch.
 * - View commands include this header beside `MeshCommandSupport.hpp`; document-only edits never pull the view into
 *   their translation units.
 *
 * @param target Resolved command target; borrowed.
 * @return The mesh view, or nullptr when the target has no view or another kind of view.
 */
inline MeshRenderView* targetMeshView(const vn::appfw::CommandTarget& target)
{
    return dynamic_cast<MeshRenderView*>(vn::appfw::gui::targetView(target));
}

/**
 * @brief The execution's resolved target view as a `MeshRenderView`, or nullptr.
 *
 * @details
 * - Commands that read or restore view state (selection, framing) use this instead of each repeating the ability cast
 *   `gui::targetView(target)` plus `dynamic_cast<MeshRenderView*>`. A console host has no target view and gets
 *   nullptr, which the command maps to `NotApplicable`.
 *
 * @param context Execution context; may be null in a fixture.
 * @return The mesh view, or nullptr.
 */
inline MeshRenderView* targetMeshView(vn::appfw::CommandExecutionContext* context)
{
    return context != nullptr ? targetMeshView(context->target()) : nullptr;
}

} // namespace meshstudio

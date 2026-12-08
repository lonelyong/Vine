#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "RoboticsDocument.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio::detail
{

/**
 * @brief The robot document family a geometry edit acts on, or null.
 *
 * @details
 * - THE GEOMETRY COMMANDS ASK THE FAMILY, NOT THE TYPE: `add_collision` / `remove_collision` / `add_visual` /
 *   `remove_visual` declare both document types and call the family's own verb, so each document answers what a
 *   geometry means for its own content (`2.33`, `2.27`, `C27`).
 *
 * @param context The execution context; may be null.
 * @return The document, or null when the target is not a robot document.
 */
RoboticsDocument* roboticsDocumentOf(vn::appfw::CommandExecutionContext* context);

/**
 * @brief The rigid body's owner a geometry command addresses, in the current document's vocabulary.
 *
 * @details
 * - AN EXPLICIT NAME WINS; otherwise the picture's selection decides, because that is the owner the user is looking at.
 *   The fallback is asked of the DOCUMENT FAMILY, never of a concrete type: a device answers its selected link, else
 *   its base link (a definition always has one to grow); a scene answers the selected object only when it is a
 *   `RigidObject` of that workcell - there is no "default object" (`G1`, `G4`).
 * - A selection left over from another document names nothing, so a stale pick can never edit the wrong body.
 *
 * @param context  The execution context; may be null.
 * @param document The robot document being edited.
 * @param argument The optional `owner` argument the caller supplied.
 * @return The owner's name, or nothing when neither the argument nor the selection names a rigid body.
 */
std::optional<vn::String> geometryOwnerOf(vn::appfw::CommandExecutionContext* context,
                                          const RoboticsDocument& document,
                                          const std::optional<vn::String>& argument);

/**
 * @brief The one parameter declaration `add_collision` and `add_visual` both state.
 *
 * @details
 * - ONE GRAMMAR FOR TWO SLOTS: both commands create the same geometry and differ only in which list it lands in, so
 *   the declaration, the `Choice` order and the file filters are written once (`G1`, `G6`).
 * - `shape` names a row of `kit::geometryTypes()` and carries that table's order; `size` and `input` are both optional
 *   because which one a call reads depends on the row, and the body answers `InvalidArguments` for the missing one
 *   (`G4`).
 *
 * @param description The command's description, used as the set's text.
 * @return One default set: shape / size / input / offset / rotation / owner.
 */
std::vector<vn::appfw::CommandParameterSet> geometryParameterSets(const vn::String& description);

/**
 * @brief The one parameter declaration `set_collision` and `set_visual` both state: an index, then one geometry.
 *
 * @details
 * - ONE GRAMMAR FOR AN EDIT: the pair states exactly what the create pair states plus the row it replaces, so a caller
 *   that can create a geometry can edit one without learning a second vocabulary (`G1`, `G6`).
 * - THE INDEX'S WORD IS THE COMMAND'S: `collision` for `set_collision`, `visual` for `set_visual` - the same spelling
 *   the remove pair uses, so one slot has one parameter name (`G4`).
 *
 * @param description       The command's description, used as the set's text.
 * @param index_name        `collision` or `visual`: the index parameter's name.
 * @param index_description The translated text that says which list the index addresses.
 * @return One default set: index / shape / size / input / offset / rotation / owner.
 */
std::vector<vn::appfw::CommandParameterSet> geometryEditParameterSets(const vn::String& description,
                                                                     const vn::String& index_name,
                                                                     const vn::String& index_description);

/**
 * @brief Builds one geometry from the current call's arguments and appends it to its owner.
 *
 * @details
 * - ONE IMPLEMENTATION FOR BOTH SLOTS: `add_collision` and `add_visual` state the same geometry and differ only in which
 *   list receives it, so the read, the worker hop, the failure mapping and the document call are written once (`G1`).
 * - THE SHAPE IS BUILT BEFORE THE TRANSACTION: a primitive is built in the body; a file row is read on a worker
 *   (`buildShape()`), and only the built shape reaches the document, so a definition clone never pays for IO (`G3`,
 *   `G10`).
 * - A MISSING SIZE OR FILE IS `InvalidArguments` (the invocation does not state what the row reads); a read failure or
 *   a refused edit is `Failed` with the kit's sentence; a wrong target or no owner is `NotApplicable`.
 * - The parameter names (`shape`, `size`, `input`, `offset`, `rotation`, `owner`) are the two commands' one spelling;
 *   both declare the same set, so this helper reads one grammar.
 *
 * @param context The execution context; may be null.
 * @param visual  true appends to `IRigidBody::visuals()`, false to `IRigidBody::collisions()`.
 * @return The command result.
 */
vn::async::Task<vn::appfw::CommandResult> addGeometryFromArguments(vn::appfw::CommandExecutionContext* context,
                                                                   bool visual);

/**
 * @brief Builds one geometry from the current call's arguments and replaces the owner's geometry at its index.
 *
 * @details
 * - THE EDIT COUNTERPART OF `addGeometryFromArguments()`: the same argument reading, the same worker hop for a file row
 *   and the same failure mapping; only the document verb differs (`setCollision()` / `setVisual()`), so the two pairs
 *   cannot read or refuse the same arguments differently (`G1`, `G6`).
 * - THE INDEX NAMES A ROW THE SURFACE LISTS: the geometry keeps its place in the owner's list, which is what makes an
 *   edit addressable twice (`G4`).
 * - A missing or negative index is `InvalidArguments`; a read failure or a refused edit is `Failed` with the kit's
 *   sentence; a wrong target or no owner is `NotApplicable`.
 *
 * @param context The execution context; may be null.
 * @param visual  true edits `IRigidBody::visuals()`, false `IRigidBody::collisions()`.
 * @return The command result.
 */
vn::async::Task<vn::appfw::CommandResult> setGeometryFromArguments(vn::appfw::CommandExecutionContext* context,
                                                                   bool visual);

} // namespace robotstudio::detail

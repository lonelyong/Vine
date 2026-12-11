#pragma once

#include <vine/vn_global.hpp>

// The kit's export macro: a Windows build must mark every symbol the content plugin, the front end or a suite imports
// from this library, and on the other platforms both branches expand to nothing. ROBOTSTUDIO_KIT_LIB is stated by that
// library's own CMake target and by nothing else; the macro's head is the owner's (`robotstudio`, the product's
// package namespace), so two products may each own a `Kit` without colliding.
#ifdef ROBOTSTUDIO_KIT_LIB
#    define ROBOTSTUDIO_KIT_API VN_EXPORT
#else
#    define ROBOTSTUDIO_KIT_API VN_IMPORT
#endif

/**
 * @brief The kit's ABI revision: a consumer compiled against a different one must be rebuilt.
 *
 * @details
 * - Bumped by a change a compiler cannot absorb from the header alone: a signature, a struct's layout (`DeviceReadResult`,
 *   `WorkcellReadResult`, `SaveResult`, `EditResult`, `DeviceSummary`, `SceneSummary`, `LinkSpec`, `DefinitionEditResult`,
 *   `JointSpec`, `DeviceKindInfo`) or an enum's width. Adding a function does not bump it: an old consumer never
 *   calls one it does not know; adding a field to a struct it already passes or returns does.
 * - 3u replaced `createDevice(name)` with the kind catalogue (`DeviceKindInfo`, `deviceKinds()`, `findDeviceKind()`):
 *   a definition's kind is a creation-time fact, so the one function that built a manipulator could not state it.
 * - 4u moved `addCollisionBody` / `removeCollisionBody` from `RigidBody&` to `IRigidBody&`: `RigidBody` and the
 *   owners' `body()` accessor are gone, because a link and a rigid object ARE their body now.
 * - 5u replaced the collision-only `CollisionShape` / `CollisionSpec` / `collisionSpec()` with the geometry vocabulary
 *   (`GeometryTypeInfo`, `GeometrySource`, `GeometrySpec`, `addVisualBody()`): a visual and a collision are the same
 *   shape and placement in two slots, and a stored shape's dimensions are read on its own row.
 * - 6u added `SceneSummary::coordinate_count`: a workcell now holds three kinds of object (device, rigid object,
 *   coordinate), and `rigid_count` states one kind, so the count of a coordinate needed its own field.
 * - 7u added `JointSpec::velocity_limit` / `acceleration_limit`: the model's `DofInfo` already carried the two
 *   per-degree-of-freedom dynamic limits, but the edit that states a joint could not carry them, so an editor had no
 *   way to read or write them.
 * - The package's `RobotStudioConfigVersion.cmake` refuses a mismatched major at configure time; this number states
 *   the binary contract a plugin and its host share.
 */
#define ROBOTSTUDIO_KIT_ABI_VERSION 7u

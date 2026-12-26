#pragma once

#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>

namespace vn::brep::detail
{

/**
 * @brief Checks that an assembly snapshot satisfies the source graph invariants.
 *
 * @details
 * - One validator is shared by edit commits and tessellation, so a snapshot accepted by an edit is exactly a snapshot
 *   the projection accepts. It checks the root, stable ids and uniqueness, body shapes and element-id tables,
 *   occurrence targets and ids, and definition-graph acyclicity.
 * - The check is read-only and backend-independent at the API level; when the OpenCASCADE backend is compiled in it
 *   also rejects a body whose opaque shape holds a null `TopoDS_Shape`.
 *
 * @param assembly Snapshot to validate; borrowed.
 * @return An empty string when the snapshot is valid, or an English diagnostic naming the first violated invariant.
 */
[[nodiscard]] vn::String validateAssembly(const Assembly& assembly);

} // namespace vn::brep::detail

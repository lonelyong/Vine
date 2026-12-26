#pragma once

#include <vine/brep/Tessellation.hpp>

namespace brepstudio
{

/**
 * @brief The B-rep display options this product opens and edits files with.
 *
 * @details
 * - Faces and edges are both requested: BrepStudio displays the solid's edges beside its faces and uses the same
 *   generic projection entries for picking and editing. The value is the one product spelling shared by the format
 *   readers and the document's edit projections.
 *
 * @return The options handed to file reads and edit re-tessellations.
 */
inline vn::brep::TessellationOptions brepDisplayOptions()
{
    vn::brep::TessellationOptions options;
    options.edges = true;
    return options;
}

} // namespace brepstudio

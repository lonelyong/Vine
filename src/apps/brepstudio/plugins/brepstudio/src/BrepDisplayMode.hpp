#pragma once

#include <cstdint>

namespace brepstudio
{

/**
 * @brief Which B-rep geometry kinds a BrepStudio view draws.
 *
 * @details
 * - The mode is presentation state of one `BrepRenderView`: `Edge` draws edge chunks only, `Face` (offered by the
 *   status-bar menu as `TopoDS_Face`) draws face chunks only, and `EdgeAndFace` draws both and is every new view's
 *   default.
 * - It switches the visibility of the already-built face/edge scene roots; it never re-tessellates, edits the
 *   document, adds undo history, dirties the document or enters configuration/payload/save data.
 */
enum class BrepDisplayMode : std::uint8_t
{
    Edge,        ///< Edges only (wireframe; faces hidden).
    Face,        ///< Faces only (edges hidden).
    EdgeAndFace, ///< Edges and faces together (default).
};

/// Initial display mode of every view: edges and faces together.
inline constexpr BrepDisplayMode kBrepDefaultDisplayMode = BrepDisplayMode::EdgeAndFace;

} // namespace brepstudio

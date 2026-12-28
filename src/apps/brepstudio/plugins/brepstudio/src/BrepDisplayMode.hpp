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

/// Which geometry roots a display mode shows.
struct BrepDisplayKinds
{
    bool faces{ true }; ///< Whether the face scene root draws.
    bool edges{ true }; ///< Whether the edge scene root draws.
};

/**
 * @brief Maps a display mode to the geometry kinds it shows.
 *
 * @details
 * - One explicit mapping keeps every mode's meaning with the enum; adding a mode value makes the switch fail to compile
 *   until its visibility is stated, and `BrepScene` only applies the result.
 *
 * @param mode Display mode to resolve.
 * @return Visibility for the face and edge roots.
 */
constexpr BrepDisplayKinds brepDisplayKinds(const BrepDisplayMode mode) noexcept
{
    switch (mode) {
    case BrepDisplayMode::Edge: return BrepDisplayKinds{ false, true };
    case BrepDisplayMode::Face: return BrepDisplayKinds{ true, false };
    case BrepDisplayMode::EdgeAndFace: return BrepDisplayKinds{ true, true };
    }
    return {};
}

/// Initial display mode of every view: edges and faces together.
inline constexpr BrepDisplayMode kBrepDefaultDisplayMode = BrepDisplayMode::EdgeAndFace;

} // namespace brepstudio

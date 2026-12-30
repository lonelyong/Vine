#include <vine/graphics/DrawAbi.hpp>

#include <cstddef>

#include <vine/math/Matrix3x3.hpp>

VN_GRAPHICS_NS_BEGIN

void packDrawBlock(const vn::math::Mat4d& model,
                   const vn::math::Mat4d& model_view,
                   float                  opacity,
                   float                  point_size,
                   VineDrawBlock&         out) noexcept
{
    // Column-major: element (row, column) of the math module's matrix lands at `column * 4 + row` of the flat array,
    // which is what the shaders (and std140) read. Written from the accessors rather than from the matrix's storage so
    // the convention is stated here, where a reader can check it against the ABI note.
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            out.model[static_cast<std::size_t>(column) * 4U + static_cast<std::size_t>(row)] = static_cast<float>(model(row, column));
        }
    }

    // params.x is the engine's transparency channel; params.y is the point size the resolved state produced (see
    // ResolvedRenderState::pointSize - the one state item whose destination is this block). z and w stay reserved for
    // the user parameter slot and pack as zero.
    out.params = { opacity, point_size, 0.0F, 0.0F };

    // The draw placement's normal matrix: transpose(inverse(mat3(model_view))). The upper-left 3x3 is taken from the
    // mat4 accessors, `Matrix3x3::inverted()` answers the original matrix on a zero determinant (a collapsed placement
    // packs the raw 3x3, see the header), and the result is written as std140 `mat3` columns: element (row, column)
    // at `column * 4 + row`, with lane 3 of every column the padding zero.
    vn::math::Matrix3x3<double> placement{};
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            placement(row, column) = model_view(row, column);
        }
    }
    const vn::math::Matrix3x3<double> normal = placement.inverted().transposed();
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            out.normal[static_cast<std::size_t>(column) * 4U + static_cast<std::size_t>(row)] = static_cast<float>(normal(row, column));
        }
        out.normal[static_cast<std::size_t>(column) * 4U + 3U] = 0.0F;
    }
}

void packBatchView(const vn::math::Mat4d& folded_projection, const vn::math::Mat4d& view, VineBatchView& out) noexcept
{
    const vn::math::Mat4d clip_from_world = folded_projection * view;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            const std::size_t index = static_cast<std::size_t>(column) * 4U + static_cast<std::size_t>(row);
            out.clip_from_world[index] = static_cast<float>(clip_from_world(row, column));
            out.view[index]            = static_cast<float>(view(row, column));
        }
    }
}

VN_GRAPHICS_NS_END

/**
 * @brief The per-draw block's PACKING RULE (the SDK's one `packDrawBlock`), device-free.
 *
 * The first case packs a NON-SYMMETRIC matrix on purpose. A transposed packing is invisible with an identity, a
 * scale or any other symmetric matrix - which is most test content - and shows up later as "the model rotates the
 * wrong way / the object is somewhere else", which reads as a modelling bug. The values are chosen so every element
 * is distinct and its position in the flat array says which convention was used.
 *
 * The value PATH (host command → plan → bytes) is a different claim and lives in the backend's own suite - the draw
 * block is uploaded and read back through a real frame in `tests/test_vk/ContentDrawTest.cpp`, whose normal probe
 * (`ANonUniformlyScaledDrawTransformsItsNormalByTheInverseTranspose`) pins this C++ rule against the vertex stage.
 */

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>

#include <vine/graphics/DrawAbi.hpp>
#include <vine/math/Matrix3x3.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>

using vn::graphics::packDrawBlock;
using vn::graphics::VineDrawBlock;
using vn::math::Mat4d;

namespace
{

/**
 * @brief A matrix whose element (row, column) is `row * 10 + column`: every element distinct, not symmetric.
 */
Mat4d nonSymmetric()
{
    Mat4d matrix;
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            matrix(row, column) = static_cast<double>(row * 10 + column);
        }
    }
    return matrix;
}

/// @brief The std140 column-major `mat3` element (row, column) of a packed block.
float normalAt(const VineDrawBlock& block, int row, int column)
{
    return block.normal[static_cast<std::size_t>(column) * 4U + static_cast<std::size_t>(row)];
}

} // namespace

TEST(DrawBlockTest, TheModelMatrixLandsColumnMajorAndTheOpacityInTheParameterSlot)
{
    VineDrawBlock block;
    packDrawBlock(nonSymmetric(), Mat4d{}, 0.375F, 1.0F, block);

    // (row, column) at `column * 4 + row`: a row-major packing would put 1 where 10 belongs (and vice versa).
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            const std::size_t index = static_cast<std::size_t>(column) * 4U + static_cast<std::size_t>(row);
            EXPECT_FLOAT_EQ(block.model[index], static_cast<float>(row * 10 + column)) << "row " << row << ", column " << column;
        }
    }

    // Translation lives in the fourth column, i.e. at the end of the flat array - the same fact seen from the bytes
    // rather than from the math.
    EXPECT_FLOAT_EQ(block.model[12], 3.0F) << "x translation";
    EXPECT_FLOAT_EQ(block.model[13], 13.0F) << "y translation";
    EXPECT_FLOAT_EQ(block.model[14], 23.0F) << "z translation";
    EXPECT_FLOAT_EQ(block.model[15], 33.0F);

    EXPECT_FLOAT_EQ(block.params[0], 0.375F);
    EXPECT_FLOAT_EQ(block.params[1], 1.0F); // the point size: one pixel, not zero
    EXPECT_FLOAT_EQ(block.params[2], 0.0F); // the reserved user slot packs as zero, not as a leftover
    EXPECT_FLOAT_EQ(block.params[3], 0.0F);
}

TEST(DrawBlockTest, ThePointSizeTravelsBesideTheOpacityWithoutTouchingIt)
{
    // A resolved point size is DATA (the vertex stage writes it to gl_PointSize), so it never becomes a pipeline's
    // business - and it must not disturb the opacity it shares a row with.
    VineDrawBlock block;
    packDrawBlock(Mat4d{}, Mat4d{}, 0.375F, 4.5F, block);

    EXPECT_FLOAT_EQ(block.params[1], 4.5F);
    EXPECT_FLOAT_EQ(block.params[0], 0.375F) << "the opacity is untouched";
}

TEST(DrawBlockTest, EveryFieldIsWrittenIncludingTheReservedSlot)
{
    // A block left as whatever the previous owner of these bytes wrote is a shader reading another drawable's
    // values, so the reserved lanes are written as zero on every call.
    VineDrawBlock block;
    block.params = { 9.0F, 9.0F, 9.0F, 9.0F };
    block.normal.fill(9.0F);

    packDrawBlock(Mat4d{}, Mat4d{}, 0.5F, 2.0F, block);

    EXPECT_FLOAT_EQ(block.params[2], 0.0F);
    EXPECT_FLOAT_EQ(block.params[3], 0.0F);
    EXPECT_FLOAT_EQ(block.params[0], 0.5F);
    EXPECT_FLOAT_EQ(block.params[1], 2.0F);
    for (std::size_t index = 0; index < block.normal.size(); ++index) {
        const float expected = (index % 4U == 3U) ? 0.0F : ((index % 4U == index / 4U) ? 1.0F : 0.0F);
        EXPECT_FLOAT_EQ(block.normal[index], expected) << "normal element " << index << " is written on every call";
    }
}

TEST(DrawBlockTest, TheNormalMatrixIsTheInverseTransposeOfTheModelView)
{
    // The draw placement's normal matrix is transpose(inverse(mat3(model_view))) in std140 mat3 columns. A
    // non-symmetric model-view is the case a transposed or raw-3x3 packing gets wrong; the expected values are the
    // product's own inverse transpose, computed here directly from the matrix's accessors.
    const Mat4d model_view = nonSymmetric();
    VineDrawBlock block;
    packDrawBlock(nonSymmetric(), model_view, 1.0F, 1.0F, block);

    vn::math::Matrix3x3<double> placement{};
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            placement(row, column) = model_view(row, column);
        }
    }
    const vn::math::Matrix3x3<double> expected = placement.inverted().transposed();
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            EXPECT_FLOAT_EQ(normalAt(block, row, column), static_cast<float>(expected(row, column))) << "row " << row << ", column " << column;
        }
        EXPECT_FLOAT_EQ(block.normal[static_cast<std::size_t>(column) * 4U + 3U], 0.0F) << "std140 column padding packs as zero";
    }

    // The translation column of the model-view is not a direction: a placement that differs only by its translation
    // packs the identity normal matrix.
    vn::math::Mat4d translated;
    translated(0, 3) = 7.0;
    translated(1, 3) = -3.0;
    translated(2, 3) = 11.0;
    VineDrawBlock moved;
    packDrawBlock(translated, translated, 1.0F, 1.0F, moved);
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            EXPECT_FLOAT_EQ(normalAt(moved, row, column), (row == column) ? 1.0F : 0.0F) << "translation is not part of a normal transform";
        }
    }
}

TEST(DrawBlockTest, ANonUniformStretchAndATurnComposeThroughTheInverseTranspose)
{
    // (A * B)^-T = A^-T * B^-T: the stretch and the turn compose in the same order the vertex stage's instanced
    // factor composes before the packed draw factor. The raw 3x3 of `turn * stretch` differs enough from the
    // inverse transpose that a wrong formula cannot pass.
    const Mat4d stretch    = vn::math::scale<double>(1.0, 16.0, 1.0);
    const Mat4d turn       = vn::math::rotate(vn::math::Vec3d(1.0, 0.0, 0.0), 0.5235987755982988);
    const Mat4d model_view = turn * stretch;

    VineDrawBlock block;
    packDrawBlock(Mat4d{}, model_view, 1.0F, 1.0F, block);

    // The authored normal (0, 1/sqrt2, 1/sqrt2) turns toward +z under the y stretch: the composition's answer.
    const double authored[3] = { 0.0, 0.7071067811865476, 0.7071067811865476 };
    double       turned[3]{};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            turned[row] += static_cast<double>(normalAt(block, row, column)) * authored[column];
        }
    }
    const double length = std::sqrt(turned[0] * turned[0] + turned[1] * turned[1] + turned[2] * turned[2]);
    ASSERT_GT(length, 1e-6);
    // The pixel witness in the backend's suite reads (0, ~113, ~228) for this normal after abs() and quantisation.
    EXPECT_NEAR(std::abs(turned[1]) / length, 0.445, 0.01);
    EXPECT_NEAR(std::abs(turned[2]) / length, 0.895, 0.01);

    // The turn alone is orthogonal: its inverse transpose is the same rotation.
    VineDrawBlock rigid;
    packDrawBlock(Mat4d{}, turn, 1.0F, 1.0F, rigid);
    EXPECT_NEAR(normalAt(rigid, 1, 1), std::cos(0.5235987755982988), 1e-6);
    EXPECT_NEAR(normalAt(rigid, 1, 2), -std::sin(0.5235987755982988), 1e-6);
    EXPECT_NEAR(normalAt(rigid, 2, 1), std::sin(0.5235987755982988), 1e-6);
    EXPECT_NEAR(normalAt(rigid, 2, 2), std::cos(0.5235987755982988), 1e-6);
}

TEST(DrawBlockTest, ASingularModelViewPacksTheOriginalUpperThreeByThree)
{
    // A placement with a zero scale on an axis collapses its subtree (graphics-material.md N7): the upper 3x3 has no
    // inverse. `Matrix3x3::inverted()` answers the ORIGINAL matrix when the determinant is zero, so the packed normal
    // is the raw upper 3x3 - deterministic, not zero and not NaN.
    const Mat4d collapsed = vn::math::scale<double>(0.0, 2.0, 3.0);

    VineDrawBlock block;
    packDrawBlock(Mat4d{}, collapsed, 1.0F, 1.0F, block);

    EXPECT_FLOAT_EQ(normalAt(block, 0, 0), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 1, 1), 2.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 2, 2), 3.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 0, 1), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 1, 0), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 0, 2), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 2, 0), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 1, 2), 0.0F);
    EXPECT_FLOAT_EQ(normalAt(block, 2, 1), 0.0F);
}

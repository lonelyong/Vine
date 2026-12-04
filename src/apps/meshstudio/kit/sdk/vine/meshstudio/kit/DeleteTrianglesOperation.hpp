#pragma once

#include <vine/meshstudio/kit/Operations.hpp>

namespace vn::meshstudio::kit
{

/**
 * @brief `kit::deleteTriangles()` with the references it removes bound to an object.
 *
 * @details
 * - The references are COPIED into the operation, so a caller may let the view's selection go after configuring
 *   it; `apply()` uses the snapshot, not the selection.
 */
class VN_MESHSTUDIOKIT_API DeleteTrianglesOperation final : public Operation
{
  public:
    /**
     * @brief Creates the operation with nothing selected; `apply()` then changes nothing.
     */
    DeleteTrianglesOperation() = default;

    /**
     * @brief Creates the operation over @p triangles.
     * @param triangles References to remove; moved into the operation.
     */
    explicit DeleteTrianglesOperation(std::vector<TriangleRef> triangles);

    /**
     * @brief The references this operation removes.
     * @return The stored references, by reference; borrowed, valid while the operation is alive.
     */
    const std::vector<TriangleRef>& triangles() const noexcept { return triangles_; }

    /**
     * @brief Replaces the references this operation removes.
     * @param triangles References to remove; copied.
     */
    void setTriangles(std::span<const TriangleRef> triangles);

    /**
     * @brief The operation's name.
     * @return `delete_triangles`.
     */
    vn::String name() const override;

    /**
     * @brief Applies `kit::deleteTriangles()` with the stored references.
     *
     * @param model Model to transform; borrowed for the call.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model) const override;

  private:
    std::vector<TriangleRef> triangles_;
};

} // namespace vn::meshstudio::kit

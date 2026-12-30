#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/// `kit::flipNormals()` as a configured operation.
class MESHSTUDIO_KIT_API FlipNormalsOperation final : public Operation
{
  public:
    FlipNormalsOperation() = default;

    /**
     * @brief The operation's name.
     * @return `flip_normals`.
     */
    vn::String name() const override;

    using Operation::apply;

    /**
     * @brief Applies `kit::flipNormals()`.
     * @param model Model to transform; borrowed.
     * @param progress Progress range; ignored.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;
};

} // namespace meshstudio::kit

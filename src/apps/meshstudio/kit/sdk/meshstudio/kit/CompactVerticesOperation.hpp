#pragma once

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/// `kit::compactVertices()` as a configured operation.
class MESHSTUDIO_KIT_API CompactVerticesOperation final : public Operation
{
  public:
    CompactVerticesOperation() = default;

    /**
     * @brief The operation's name.
     * @return `compact_vertices`.
     */
    vn::String name() const override;

    using Operation::apply;

    /**
     * @brief Applies `kit::compactVertices()`.
     * @param model Model to transform; borrowed.
     * @param progress Progress range; ignored.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;
};

} // namespace meshstudio::kit

#pragma once

#include <cstdint>

#include <meshstudio/kit/Operations.hpp>

namespace meshstudio::kit
{

/// `kit::renameNode()` with its target node and name bound to an object.
class MESHSTUDIO_KIT_API RenameNodeOperation final : public Operation
{
  public:
    /// Creates the operation with node index 0 and an empty name.
    RenameNodeOperation() = default;

    /**
     * @brief Creates the operation with a target node and name.
     * @param node Node index into `Model::nodes()`.
     * @param name New node name; copied.
     */
    RenameNodeOperation(std::uint32_t node, vn::String name);

    /**
     * @brief Returns the target node index.
     * @return The node index.
     */
    std::uint32_t node() const noexcept { return node_; }

    /**
     * @brief Sets the target node index.
     * @param node Node index into `Model::nodes()`.
     */
    void setNode(std::uint32_t node) noexcept { node_ = node; }

    /**
     * @brief Returns the new node name.
     * @return The stored name, by reference; borrowed, valid while the operation is alive.
     */
    const vn::String& nodeName() const noexcept { return name_; }

    /**
     * @brief Sets the new node name.
     * @param name New node name; copied.
     */
    void setNodeName(const vn::String& name) { name_ = name; }

    /**
     * @brief The operation's name.
     * @return `rename_node`.
     */
    vn::String name() const override;

    using Operation::apply;

    /**
     * @brief Applies `kit::renameNode()` with the stored node and name.
     * @param model Model to transform; borrowed.
     * @param progress Progress range; ignored.
     * @return What the operation produced.
     */
    OperationResult apply(vn::models::Model& model, vn::progress::ProgressRange progress) const override;

  private:
    std::uint32_t node_{ 0 };
    vn::String    name_;
};

} // namespace meshstudio::kit

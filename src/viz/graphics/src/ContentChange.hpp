#pragma once

#include <atomic>
#include <cstdint>

#include <vine/graphics/ContentId.hpp>
#include <vine/graphics/graphics_global.hpp>

VN_GRAPHICS_NS_BEGIN

class Node;

namespace detail
{

/**
 * @brief Receives the id of a node whose own facts changed under the root this observer is attached to.
 *
 * @details
 * - SUBJECT: the node tree. A node mutates itself and then notifies the observers attached to its ROOT; the node
 *   itself remains unaware of scenes and derived state.
 * - RECEIVER: `SceneChangeFeed` is the one observer a Scene publisher owns (one subscription per Scene; scenes share
 *   a root independently). Its callback records an id only; it never reads graph state or publishes.
 * - CONTRACT: called on the content thread AFTER the mutation landed; must not edit the graph, publish or unregister
 *   itself. The root never calls an observer from its destructor; `NodeSubscription` detaches before its root share
 *   is released.
 */
class NodeChangeObserver
{
  public:
    virtual ~NodeChangeObserver() = default;

    /**
     * @brief Records that @p node changed (called after its mutation, on the content thread).
     *
     * @param node           The changed node's id.
     * @param visible_subtree Whether @p node was on a visible chain for the mutation: true when a published row can
     *                        name it or a descendant, false when the edit stayed inside a hidden subtree (a block
     *                        with no published rows). A visibility change that can make rows appear or disappear
     *                        reports true.
     */
    virtual void nodeChanged(vn::graphics::NodeId node, bool visible_subtree) noexcept = 0;

    /** @brief Records that an unspecified set of nodes below the root was invalidated as a whole. */
    virtual void subtreeInvalidated() noexcept = 0;
};

/**
 * @brief RAII attachment of one observer to one root subtree.
 *
 * @details
 * - The receiver owns the subscription; the root owns the observer list. A moved-from subscription is empty.
 * - The caller guarantees the root outlives the subscription; `SceneChangeFeed` holds the root share beside its
 *   subscription so the guarantee is structural for scenes.
 */
class NodeSubscription final
{
  public:
    NodeSubscription() noexcept = default;

    NodeSubscription(const NodeSubscription&)            = delete;
    NodeSubscription& operator=(const NodeSubscription&) = delete;

    /** @brief Attaches @p observer to @p root. */
    static NodeSubscription attach(Node& root, NodeChangeObserver& observer);

    /** @brief Takes over @p other's attachment; @p other becomes empty. */
    NodeSubscription(NodeSubscription&& other) noexcept;
    /** @brief Detaches the current attachment and takes over @p other's. */
    NodeSubscription& operator=(NodeSubscription&& other) noexcept;

    /** @brief Detaches the attachment if any (idempotent; does not call the observer). */
    ~NodeSubscription();

    /** @brief Answers whether this token names an attachment. */
    explicit operator bool() const noexcept
    {
        return root_ != nullptr && observer_ != nullptr;
    }

  private:
    NodeSubscription(Node& root, NodeChangeObserver& observer) noexcept;

  private:
    Node*                root_{ nullptr };
    NodeChangeObserver*  observer_{ nullptr };
};

/// The process-wide value-edit clock: Material / MaterialInstance / ShaderProgram mutators move it once.
inline std::atomic<std::uint64_t> g_content_value_epoch{ 0 };

inline void announceContentValueChange() noexcept
{
    g_content_value_epoch.fetch_add(1, std::memory_order_relaxed);
}

inline std::uint64_t contentValueEpoch() noexcept
{
    return g_content_value_epoch.load(std::memory_order_relaxed);
}

} // namespace detail

VN_GRAPHICS_NS_END

#pragma once

#include <vine/async/async_global.hpp>

#include <cassert>
#include <type_traits>

VN_ASYNC_NS_BEGIN

namespace detail
{

template <typename Node>
class WaiterQueue;

/**
 * @brief Link base for the nodes of a WaiterQueue.
 *
 * @details
 * - The waiter node owns the two links, not the queue: waiters live in the awaiting coroutine
 *   frames, so a queue stores only its ends and never allocates.
 * - Public inheritance lets WaiterQueue reach the link through a static cast; the pointer fields
 *   stay private to the queue.
 *
 * @tparam Node The waiter type; must derive publicly from WaiterLink<Node>.
 */
template <typename Node>
class WaiterLink {
  public:
    WaiterLink() noexcept = default;

    WaiterLink(const WaiterLink&)            = delete;
    WaiterLink& operator=(const WaiterLink&) = delete;

  private:
    friend class WaiterQueue<Node>;

    Node* next_{ nullptr };
    Node* prev_{ nullptr };
};

/**
 * @brief Doubly-linked FIFO queue of waiter nodes that live in coroutine frames.
 *
 * @details
 * - Every synchronisation primitive in the module needs the same intrusive queue, so one
 *   implementation is shared: the link rule (the unlink detaches the old head from its
 *   successor before the head can be reused) is written once. tokio's sync primitives share one
 *   intrusive list the same way, and cppcoro / folly reach the same shape with their own waiter
 *   lists.
 * - The queue does not allocate and stores only the two ends. A queued node must be unlinked
 *   before its frame is destroyed; `unlink` asserts membership because every caller tracks the
 *   node's own registration state (its handle or queued flag), not the links.
 *
 * @tparam Node The waiter type; must derive publicly from WaiterLink<Node>.
 */
template <typename Node>
class WaiterQueue {
  public:
    WaiterQueue() noexcept = default;

    WaiterQueue(const WaiterQueue&)            = delete;
    WaiterQueue& operator=(const WaiterQueue&) = delete;

    /**
     * @brief Returns whether no node is queued.
     *
     * @return true when the queue is empty.
     */
    bool empty() const noexcept
    {
        return head_ == nullptr;
    }

    /**
     * @brief Returns the first queued node without removing it.
     *
     * @return The head node; must not be called on an empty queue.
     */
    Node* front() const noexcept
    {
        assert(head_ != nullptr);
        return head_;
    }

    /**
     * @brief Appends a node at the tail.
     *
     * @param node Node to append; must not already be queued.
     */
    void pushBack(Node& node) noexcept
    {
        auto& link = linkOf(node);
        assert(link.prev_ == nullptr && link.next_ == nullptr);
        link.prev_ = tail_;
        if (tail_) {
            linkOf(*tail_).next_ = &node;
        }
        else {
            head_ = &node;
        }
        tail_ = &node;
    }

    /**
     * @brief Removes and returns the first node.
     *
     * @return The former head, or null when the queue is empty.
     */
    Node* popFront() noexcept
    {
        Node* node = head_;
        if (node) {
            unlink(*node);
        }
        return node;
    }

    /**
     * @brief Removes a queued node.
     *
     * @param node Node to remove; must be queued.
     */
    void unlink(Node& node) noexcept
    {
        auto& link = linkOf(node);
        assert(link.prev_ != nullptr || head_ == &node);
        if (link.prev_) {
            linkOf(*link.prev_).next_ = link.next_;
        }
        else {
            head_ = link.next_;
        }
        if (link.next_) {
            linkOf(*link.next_).prev_ = link.prev_;
        }
        else {
            assert(tail_ == &node);
            tail_ = link.prev_;
        }
        link.prev_ = nullptr;
        link.next_ = nullptr;
    }

    /**
     * @brief Invokes fn on every queued node in order.
     *
     * @details
     * - The callback must not modify the queue (link, unlink or pop), because the iteration
     *   reads the next link after each call.
     *
     * @tparam Fn Callback taking `Node&`.
     * @param fn Callback to invoke per node.
     */
    template <typename Fn>
    void forEach(Fn&& fn) noexcept(std::is_nothrow_invocable_v<Fn&, Node&>)
    {
        for (Node* node = head_; node != nullptr; node = linkOf(*node).next_) {
            fn(*node);
        }
    }

  private:
    static WaiterLink<Node>& linkOf(Node& node) noexcept
    {
        return node;
    }

    Node* head_{ nullptr };
    Node* tail_{ nullptr };
};

} // namespace detail

VN_ASYNC_NS_END

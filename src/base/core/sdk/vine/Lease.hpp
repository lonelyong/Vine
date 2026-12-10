#pragma once

#include "core_global.hpp"

#include <atomic>
#include <memory>

#include <vine/raw_ptr.hpp>

VN_CORE_NS_BEGIN

namespace detail
{

/**
 * @brief The shared cell a Lease reads: the one place a watched owner's liveness is stated.
 *
 * @details
 * - SHARED, NOT COPIED. N holders read one cell, so the owner states "alive" and "gone" once and every holder sees the
 *   same answer; a holder holds a reference to the cell, never its own copy of the flag.
 * - IT DOES NOT OWN THE TARGET. The question is "is it still there", not "keep it there", so the target is a raw_ptr
 *   and never touches a reference count.
 * - THE TWO VERBS ARE THE WHOLE OWNER SIDE, and they carry the memory orders, so a call site never chooses one: an asker
 *   that observes "gone" also observes what the owner wrote before it said so.
 * - THE TARGET IS ATOMIC BECAUSE THE TWO SIDES ARE ON DIFFERENT THREADS in the case the type exists for: a frame's thread
 *   asks while the owner's thread destroys (an app releasing a buffer the renderer caches). A plain pointer here would
 *   be a data race; the pair is a release store against an acquire load.
 *
 * @tparam T The watched type.
 */
template <typename T>
struct LeaseCell {
    /**
     * @brief States that the owner is alive (owner side, from its constructor).
     *
     * @param owner The object every lease of this cell names.
     */
    void announceAlive(raw_ptr<T> owner) noexcept
    {
        target_.store(owner, std::memory_order_release);
    }

    /**
     * @brief States that the owner is gone (owner side, from its destructor body).
     *
     * @details
     * - IT BELONGS IN THE DESTRUCTOR BODY, not in a member: the body runs before the members the owner owns are
     *   released, and a holder reading the cell during that window must already have its answer.
     */
    void announceDead() noexcept
    {
        target_.store(nullptr, std::memory_order_release);
    }

    /**
     * @brief Gets the owner while it lives.
     *
     * @return The owner, or nullptr once announceDead ran.
     */
    [[nodiscard]] raw_ptr<T> target() const noexcept
    {
        return target_.load(std::memory_order_acquire);
    }

  private:
    std::atomic<raw_ptr<T>> target_{ nullptr }; ///< The owner while it lives; cleared by announceDead.
};

} // namespace detail

/**
 * @brief A borrowed handle that says whether the object it borrows is still alive.
 *
 * @details
 * - WHY NOT raw_ptr. A raw pointer is a borrow with no validity. A holder that may outlive its target therefore
 *   either calls into freed memory or takes an OWNING reference to prevent that - and an owning reference from a
 *   child to its parent inverts ownership, so the parent is kept alive by the thing it is supposed to own. Both
 *   outcomes are real: the first is undefined behaviour, the second is a leak that looks like a design.
 * - WHY NOT intrusive_ptr. Ownership is a different question. A lease never extends a lifetime; it only reports
 *   that a lifetime ended.
 * - HOW IT WORKS. The owner keeps one shared cell (see detail::LeaseCell), states "alive" when it is constructed and
 *   "gone" in its destructor body; every lease it hands out reads that same cell. Two consequences are the whole
 *   value: the invalidation happens BEFORE the owner's storage goes away, so a holder can never observe a
 *   half-destroyed object; and the cell outlives the owner (holders share it), so READING an invalid lease is safe
 *   and returns nullptr.
 * - MANY HOLDERS, ONE CELL, NO LIST. N leases of one owner are N handles over one cell: the owner allocates it once,
 *   when it is constructed, and every lease it mints shares it - so a holder that stops asking just drops its handle.
 *   There is no registration to forget, no per-holder node, and nothing walks the holders when the owner ends. That is
 *   what a cache needs when an entry may end for a reason other than the owner's death (an eviction, a new revision):
 *   the entry is the holder, so dropping it is the whole unsubscription.
 * - WHAT THE HOLDER OWES. Nothing, and that is the point: a lease can be stored in an object whose lifetime is not
 *   related to the target's, and the use site asks (if (lease)) instead of relying on an invariant nobody can
 *   check.
 *
 * @warning
 * - ASKING IS SAFE FROM ANY THREAD; USING THE ANSWER IS NOT MADE SAFE BY THIS. A non-null get() says "it was alive at
 *   the load", not "it stays alive while I use it": only a thread that has quiesced the owner's other users (or holds
 *   its own strong reference) may dereference the answer. The intended cross-thread use is the other direction - a
 *   cache that EVICTS on "gone" and treats "alive" as "ask again next frame".
 * - The owner states "gone" in its destructor BODY. A destructor that forgets it leaves the cell naming storage that
 *   the destructor is releasing, so every holder keeps reading a non-null answer for a dead object.
 *
 * @tparam T The borrowed type. It is the owner (it mints the cell), so it needs no base class and no cooperation
 *         with the reference counter; the cell (`detail::LeaseCell`) is what relates the two.
 */
template <typename T>
class Lease {
  public:
    /** @brief Constructs an empty lease, which refers to nothing and reports false. */
    Lease() noexcept = default;

  public:
    /**
     * @brief Gets the borrowed object.
     *
     * @details
     * - A null answer is normal, not an error: it means the owner has been destroyed (or this lease was never
     *   minted), and the caller uses it the same way it uses any other "nothing there" answer.
     *
     * @return The object while its owner lives, nullptr afterwards.
     */
    [[nodiscard]] raw_ptr<T> get() const noexcept
    {
        return (cell_ != nullptr) ? cell_->target() : nullptr;
    }

    /**
     * @brief Gets whether the borrowed object is still alive.
     *
     * @return true when get() returns an object.
     */
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return get() != nullptr;
    }

  private:
    friend T;

    /**
     * @brief Wraps the cell the owner minted (owner side; see the class note).
     *
     * @param cell Cell the owner keeps for its whole lifetime (must not be null).
     */
    explicit Lease(std::shared_ptr<detail::LeaseCell<T>> cell) noexcept
      : cell_(std::move(cell))
    {}

  private:
    std::shared_ptr<detail::LeaseCell<T>> cell_{}; // The validity bit this lease reads (null when empty).
};

VN_CORE_NS_END

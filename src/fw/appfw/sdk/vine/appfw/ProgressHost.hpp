#pragma once

#include "appfw_global.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include <vine/progress/ProgressIndicator.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_APPFW_NS_BEGIN

class ProgressWait;

/**
 * @brief Ambient per-operation progress host (RAII).
 *
 * A host wraps the progress state of one long-running operation: a
 * ProgressIndicator (the progress arithmetic lives in the progress module), an
 * owned cancellation source and an optional stage label. It registers itself in a
 * process-wide registry for the duration of the operation, so code running inside
 * the operation can reach it and the UI can observe all running operations. That
 * registry, the foreground stack and the change signal are application state, which
 * is why the host lives here rather than next to the arithmetic it drives.
 *
 * Multiple hosts may be active concurrently. LongRunning commands form a
 * foreground stack: nested LongRunning commands of a FOREGROUND task push their
 * host on top of the parent's, so the innermost running command drives the main
 * progress bar, and when it ends the parent's host is restored automatically. A
 * background task's nested children stay off the stack with it. Hosts outside the
 * stack are background hosts that run in parallel and are shown by the status bar's
 * badge and the task list. New hosts are background by default; the command layer
 * promotes a foreground chain's LongRunning commands with setForeground(true).
 *
 * The host performs no presentation; a presenter subscribes to changed() and
 * renders currentSnapshot()/foregroundSnapshots() when it is called, so nothing has to poll.
 * Position updates are thread-safe, so the operation may report progress from a
 * worker thread while the presenter renders on the main thread.
 *
 * Operations report progress by carving scopes out of the root scale. A command
 * reports through the progress surface the framework handed it
 * (CommandExecutionContext::progress()), and prefers the scope() helper, which
 * hides the one-shot ProgressRange entirely:
 *
 *     OperationProgress progress = context->progress();   // inert when unobserved
 *     ProgressScope scope = progress.scope(u8"Exporting", count);
 *     for (...) { scope.next(1); ... }
 *
 * foregroundHost() names a DIFFERENT host: the one that drives the main bar.
 * A background task's host is registered and listed but is not on that stack, so
 * a background command that asked foregroundHost() would report into the bar owner.
 */
class VN_APPFW_API ProgressHost {
  public:
    /**
     * @brief Value snapshot of one host: what a presenter draws, with nothing borrowed.
     *
     * @details
     * - An observer may run on the application thread while the operation - and with it its host - is
     *   destroyed on a worker thread. A pointer into the registry cannot survive that, so a presenter takes
     *   a snapshot under the registry lock and draws from the copy.
     *
     * @note `id` names the host instance without pointing at it: a presenter uses it to tell "a new
     *       operation owns the bar" from "the same one reported again".
     */
    struct Snapshot {
        /// Identity of the host instance, unique in the process and stable for its lifetime.
        std::uint64_t id{ 0 };
        /// Overall progress of that host in [0, 1].
        double position{ 0.0 };
        /// What this operation IS (the task identity), fixed by its creator for the host's whole lifetime; empty when unset.
        ///
        /// @note Separate from label on purpose: the title names the task ("Simplifying the model"), the label names the
        ///       stage it is in right now. A task list row needs both, and one field cannot answer both questions.
        String title;
        /// Stage label at the time of the snapshot; empty when unset.
        String label;
        /// Shared cancellation state: it stays valid (and request_stop() stays meaningful) after the host is gone.
        ///
        /// @note `stop_requested()` is the cancel-requested fact every presenter draws from: a requested stop fires
        ///       `changed()`, so the "Cancelling…" state needs no polling and no second flag.
        std::stop_source cancelSource;
    };

    /**
     * @brief One registry answer: the foreground chain and every active host, sampled together.
     *
     * @details
     * - Both lists come from ONE lock acquisition, so a host cannot be counted as "background" by a read that
     *   happened before it joined the stack: the split `active - foreground` is a fact of one instant.
     * - `foreground` is outermost first (the stack); `active` is registration order (the task list's order). Both hold
     *   value copies, so the caller may draw after the hosts are gone.
     * - These are the PRESENTATION lists: a host in a waiting scope (`OperationProgress::waiting()`) is alive but not
     *   working, so it is omitted, and a foreground chain containing one is omitted whole (the parent is blocked by the
     *   waiting child); those hosts are not counted as background either. The occupancy queries (`hasForegroundHost()`,
     *   `hasActiveHosts()`, `activeHostCount()`) still count them. One rule here replaces every presenter's filter.
     * - `backgroundCount()` is derived here rather than by each presenter: "operations running beside the foreground
     *   chain" is one rule, and the status bar's badge and the task list's role column ask the same question.
     *
     * @note A presenter takes this once per refresh instead of calling foregroundSnapshots() and activeHostCount()
     *       separately - the two would answer from two different instants.
     */
    struct View {
        /// The foreground stack, outermost first; empty when nothing owns the bar.
        std::vector<Snapshot> foreground;
        /// Every active host, in registration order.
        std::vector<Snapshot> active;

        /**
         * @brief Hosts running beside the foreground chain (the badge's count).
         *
         * @return active.size() - foreground.size(), never negative.
         */
        std::size_t backgroundCount() const noexcept
        {
            return active.size() >= foreground.size() ? active.size() - foreground.size() : 0;
        }
    };

    /**
     * @brief Returns one consistent PRESENTATION view of the registry.
     *
     * This is the observer's single read: the presented foreground chain and every presented active host, sampled
     * under one lock, so a presenter's "who drives the bar" and "how many run beside it" cannot disagree. Hosts in a
     * waiting scope (and the foreground chain they block) are omitted; the occupancy queries still count them.
     *
     * @return The presented foreground chain and active hosts, sampled together.
     */
    static View currentView();

  public:
    /**
     * @brief Constructs a background host owning its own cancellation source.
     */
    ProgressHost();

    /**
     * @brief Constructs a background host observing an external source.
     *
     * The indicator binds to the source's token, and cancelSource() refers to
     * the same shared stop state, so requesting a stop through either the
     * source or the host cancels the operation. Used by the command layer so
     * the UI cancel button and the command's own stop token stay in sync.
     *
     * @param source Cancellation source shared with the operation.
     */
    explicit ProgressHost(std::stop_source source);

    /**
     * @brief Constructs a background host observing an external source, titled for the task list.
     *
     * @details
     * - The title is set here and never changes, because "what this operation is" is a fact of the whole run, while
     *   the stage label moves. A presenter that lists tasks reads both from Snapshot.
     * - Passing it to the constructor rather than through a setter is what makes "set once" structural: an observer can
     *   never read a host whose identity is still being decided.
     *
     * @param source Cancellation source shared with the operation.
     * @param title  What the operation is, in the user's words; may be empty.
     */
    ProgressHost(std::stop_source source, String title);

    ~ProgressHost();

    ProgressHost(const ProgressHost&)            = delete;
    ProgressHost& operator=(const ProgressHost&) = delete;

    /**
     * @brief Returns the host that drives the main progress bar (the top of the foreground stack), or nullptr.
     *
     * This is the innermost running foreground operation. Safe to call from any thread.
     *
     * @note The pointer is BORROWED: it is alive only while its operation runs. An observer, which outlives the
     *       operation it draws, takes currentSnapshot() / foregroundSnapshots() instead; a caller that only asks
     *       WHETHER the bar is held uses hasForegroundHost().
     * @note A host in a waiting scope (waiting for the user) is still returned: it occupies the slot. The presentation
     *       reads omit it and the chain it blocks while the wait lasts.
     * @note A COMMAND must not use this to find its own host: a background task is not on this stack, so this query
     *       would name the task that owns the bar. A command reads CommandExecutionContext::progress() instead.
     *
     * @return The host that drives the bar, or nullptr when the stack is empty.
     */
    static rptr<ProgressHost> foregroundHost();

    /**
     * @brief Returns whether a host currently owns the main progress bar.
     *
     * @details
     * - This is the one-bit question the command gate asks ("is the bar held?"): true while the foreground stack is
     *   non-empty, whoever put the host there - a LongRunning command, a nested child of a foreground task, or an
     *   embedder around a block of work.
     * - Use it instead of testing foregroundHost() when no pointer is needed: that query names the bar owner, and a
     *   caller that only asks whether the bar is held would otherwise borrow a pointer it must not keep.
     *
     * @note A host in a waiting scope (waiting for the user) still holds its slot, so this answers true; presenters
     *       skip it through the snapshot reads.
     *
     * @return true when the foreground stack is non-empty.
     */
    static bool hasForegroundHost();

    /**
     * @brief Returns whether any host is currently active.
     *
     * Includes foreground-stack and background hosts. The name pairs with hasForegroundHost(), which asks the
     * narrower question (does a host drive the bar).
     *
     * @note Occupancy, not presentation: a host waiting for the user is still registered.
     *
     * @return true if at least one operation is running.
     */
    static bool hasActiveHosts();

    /**
     * @brief Returns the presentation snapshot of the foreground host, or nothing when nothing is presented.
     *
     * This is how an OBSERVER reads the foreground state: the copy is taken under the registry lock, so it is
     * safe while the operation destroys its host on another thread. foregroundHost() is the borrowed identity a
     * test asserts on; currentSnapshot() is the value an observer draws.
     *
     * @note A host waiting for the user (`OperationProgress::waiting()`) is alive but not working, so it (and a
     *       chain blocked by such a host) reads as nothing here while `hasForegroundHost()` stays true.
     *
     * @return The foreground snapshot, or std::nullopt when nothing is on the stack or the chain waits for the user.
     */
    static std::optional<Snapshot> currentSnapshot();

    /**
     * @brief Returns the presentation snapshots of the foreground stack, outermost first.
     *
     * The stack is the chain of nested LongRunning commands; a presenter uses the labels to render the chain
     * breadcrumb. Like currentSnapshot(), the copy is what makes the read safe across a concurrent host
     * destruction.
     *
     * @return One snapshot per presented foreground host, outermost first; empty when nothing is on the stack or the
     *         chain waits for the user.
     */
    static std::vector<Snapshot> foregroundSnapshots();

    /**
     * @brief Returns the presentation snapshots of every presented host, in registration order.
     *
     * This is the observer's view of every running operation - foreground stack and background hosts together - and it
     * is what a task list draws. The copy is taken under the registry lock, which is what makes the read safe while the
     * operations register and destroy their hosts on other threads. A host waiting for the user is omitted, and so is
     * the foreground chain such a host blocks; the occupancy queries still count them.
     *
     * @note Order is registration order, not stack order: a presenter that marks the foreground chain asks
     *       foregroundSnapshots() and matches the ids it reports. A presenter that needs BOTH this list and the
     *       chain takes currentView() once, so the two lists belong to the same instant.
     *
     * @return One snapshot per presented host; empty when nothing is running or everything is waiting for the user.
     */
    static std::vector<Snapshot> activeSnapshots();

    /**
     * @brief Returns how many hosts are registered, foreground and background together.
     *
     * @note Occupancy, not presentation: a host waiting for the user is still registered. Prefer
     *       `currentView().backgroundCount()` when the answer is "hosts running beside the foreground chain":
     *       counting here and reading foregroundSnapshots() separately would sample two instants.
     *
     * @return The number of active hosts.
     */
    static std::size_t activeHostCount();

    /**
     * @brief Returns the signal fired whenever the observable state changes.
     *
     * Fired when a host registers or unregisters, when a host is pushed on or
     * removed from the foreground stack, when a stage label is set, when a host
     * enters or leaves a waiting scope, when a stop is requested through any copy
     * of the host's shared cancel state, and when an indicator's position crosses
     * a percent step (or reaches its end, or is reset by a new run). Position
     * changes are coalesced at the source for exactly that reason - reporting one
     * item at a time must not cost one notification per item.
     *
     * The signal carries no payload on purpose: the unregister notification is
     * fired while that host is still being destroyed, so naming it would hand
     * observers a dying object. A handler re-samples currentSnapshot() /
     * foregroundSnapshots() instead - a value copy taken under the registry lock,
     * which costs no more than a look at the registry it was about to read anyway.
     *
     * Fired on the thread that changed the state, which is not necessarily the
     * application thread, so a presentation handler marshals itself. It is fired
     * with no lock held, and firing it costs nothing while nobody subscribed.
     *
     * @return The change signal; subscribe with the returned handle in a member.
     */
    static Signal<>& changed();

    /**
     * @brief Returns the raw pointers of every active host.
     *
     * @details
     * - This is the IDENTITY view of the registry, for the operation side, tests and diagnostics: it tells a caller
     *   whether a host it holds is registered and in which order, without copying it.
     * - A presenter must NOT use it. The pointers are borrowed and the operation destroys its host on whichever thread
     *   it ran on, so a pointer kept across a notification is the use-after-free the snapshot API exists to prevent;
     *   a presenter draws activeSnapshots() / currentView() instead.
     *
     * @return The live hosts in registration order, borrowed.
     */
    static std::vector<ProgressHost*> activeHosts();

    /**
     * @brief Returns the raw pointers of the foreground stack, outermost first.
     *
     * @details
     * - The stack is the chain of nested LongRunning commands (depth, not occupancy); its last element is the host the
     *   main bar draws. This is the identity view of the same fact currentView().foreground reports as values.
     * - Borrowed like activeHosts(): for the operation side, tests and diagnostics; a presenter renders
     *   foregroundSnapshots() / currentView().foreground.
     *
     * @return The foreground stack in stack order, borrowed; empty when nothing owns the bar.
     */
    static std::vector<ProgressHost*> foregroundStack();

    /**
     * @brief Pushes this host onto / removes it from the foreground stack.
     *
     * Promoting pushes on top of the current foreground (so a nested child of a
     * foreground task takes over the bar); demoting removes it from the stack. The
     * host destructor also removes it, restoring the previous foreground. The
     * command layer promotes only a foreground chain's hosts: a background task's
     * hosts stay off the stack, its nested children included.
     *
     * @param fg true to push, false to remove.
     */
    void setForeground(bool fg = true);

    /**
     * @brief Returns whether this host is part of the foreground stack.
     *
     * true for the hosts the command layer put on the stack (a foreground chain's
     * LongRunning commands); false for a background task's hosts, its children included.
     *
     * @return true if this host is in the foreground stack.
     */
    bool isForeground() const;

    /**
     * @brief Returns the progress indicator backing this host.
     *
     * @return The indicator.
     */
    progress::ProgressIndicator& indicator();

    /**
     * @brief Returns the progress indicator backing this host.
     *
     * @return The indicator.
     */
    const progress::ProgressIndicator& indicator() const;

    /**
     * @brief Returns the cancellation source of this operation.
     *
     * The UI cancel button calls request_stop() on it; the operation observes
     * the request through ProgressScope::isCancelled() or indicator().token().
     *
     * @return The cancellation source.
     */
    std::stop_source& cancelSource();

    /**
     * @brief Returns the cancellation source of this operation.
     *
     * @return The cancellation source.
     */
    const std::stop_source& cancelSource() const;

    /**
     * @brief Returns the root range covering the whole [0, 1] scale.
     *
     * Pass it to a ProgressScope to map the operation's stages onto the global
     * progress. The range is a move-only handle: exactly one ProgressScope can take it over (by std::move), and
     * every call resets the indicator. Call it once at the start of the operation
     * and prefer scope() for the common top-level-stage case.
     *
     * @return The root progress range.
     */
    progress::ProgressRange range();

    /**
     * @brief Creates the top-level scope covering the whole [0, 1] scale, and names the stage it starts.
     *
     * @details
     * - Preferred over range(): it hides the one-shot ProgressRange entirely, so
     *   the operation cannot trip over its move-only semantics. The returned
     *   scope maps its local [0, max] range onto the global scale; nest further
     *   scopes inside it for sub-stages.
     * - The name is written as the host's stage label, because that is the fact every presenter draws, and the same
     *   name is carried by the returned scope as the stage's identity (for a consumer that walks `name()` + `parent()`).
     *   The label is stored before the scale is reset, so an observer never sees the new stage at the previous stage's
     *   position, and the transition is published exactly once: by the reset when it is visible, by this call when
     *   the position nobody was told about cannot announce it (`ProgressIndicator::announcedPosition()`).
     * - An empty name leaves the current label alone, so scope() with no argument cannot erase the stage an
     *   operation already set.
     * - The call resets the scale: use one top-level scope per run, not one beside a range() call.
     *
     * @param name Stage label; empty leaves the current label alone.
     * @param max Local range length.
     * @return The operation's top-level progress scope.
     */
    progress::ProgressScope scope(const String& name = {}, double max = 1.0);

    /**
     * @brief Sets a human-readable label describing the current stage.
     *
     * Setting the label it already has changes nothing and does not notify, so a
     * stage that re-announces its name is free.
     *
     * @param label Stage label, may be empty.
     */
    void setLabel(const String& label);

    /**
     * @brief Returns the current stage label.
     *
     * Returned by value on purpose: the label is written by the operation, which
     * may be any thread, while observers read it from the thread they run on. The
     * copy is what makes the read safe without making the caller hold a lock.
     *
     * @return The stage label.
     */
    String label() const;

  private:
    friend class ProgressWait;

    /**
     * @brief Marks the start of a waiting scope; the host stays registered and on its stack.
     *
     * @details
     * - Reached only through `OperationProgress::waiting()` / `ProgressWait`; the presentation reads omit a waiting
     *   host (and the chain it blocks), so presenters need no filter of their own.
     * - Counted, so nested scopes release in any order; `changed()` fires when the state flips.
     */
    void beginWaiting();

    /**
     * @brief Marks the end of one waiting scope; `changed()` fires when the last scope ends.
     */
    void endWaiting();

    /**
     * @brief Whether at least one waiting scope is open on this host; read under the registry lock.
     *
     * @return true while the host is waiting for the user and must not be presented as work.
     */
    bool isWaiting() const noexcept;

    /**
     * @brief Stores the stage label without publishing the change; true when the stored value changed.
     *
     * @details
     * - A stage transition must not be observable half-done. `scope()` stores the new label here, consumes the reset
     *   (whose announcement already reads the new label at zero), and then publishes once; an observer that samples from
     *   any announcement therefore never sees the new stage at the previous stage's position.
     *
     * @param label Stage label to store.
     * @return true when the stored value changed.
     */
    bool storeLabel(const String& label);

    /**
     * @brief Builds the value a presenter reads; the caller holds the registry lock.
     *
     * Taking the label mutex here is the one nesting this class has (registry -> label), which is safe
     * because nothing takes the label mutex before the registry one.
     *
     * @return This host as a value snapshot.
     */
    Snapshot snapshotLocked() const;

    // stop_source_ is declared first so the indicator and the observer can bind to its token.
    std::stop_source            stop_source_;
    progress::ProgressIndicator indicator_;
    /// Publishes a stop request as a state change: any copy of the shared stop state (a snapshot's cancel button,
    /// cancelCurrent(), cancelAll()) requests it, and presenters redraw to "Cancelling…" without polling. Registered
    /// after the host is visible, so a stop already requested when the host registers notifies once, knowing the host.
    std::optional<std::stop_callback<void (*)()>> cancel_observer_;

    /// Identity of this host instance; a snapshot names the host by it without pointing at it.
    const std::uint64_t id_;

    /// Open waiting scopes; presentation reads omit this host while it is non-zero, occupancy queries still count it.
    std::atomic<std::uint32_t> waiting_count_{ 0 };

    /// What this operation is, fixed at construction and read by the snapshots.
    const String title_;

    /// Guards label_, which the operation writes and observers read.
    mutable std::mutex label_mutex_;
    String             label_;
};

VN_APPFW_NS_END

#pragma once

#include "appfw_global.hpp"

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>
#include <vine/Ptr.hpp>

VN_APPFW_NS_BEGIN

class ProgressHost;

/**
 * @brief RAII scope marking an operation as WAITING for the user (a prompt, a picker) rather than working.
 *
 * @details
 * - Created by `OperationProgress::waiting()`; an unobserved surface yields an inert scope. While it lives the host
 *   stays registered and holds its slot (the command gate is unchanged), but presenters do not draw it as running
 *   work: the registry's presentation reads (`currentSnapshot()`, `currentView()`, snapshots) omit it and the
 *   foreground chain it blocks, so the status bar hides its bar and cancel, the task list omits its row and the
 *   console prints nothing.
 * - Move-only; dropping it ends the wait. The host outlives the scope, because the execution frame ends before its
 *   host does.
 */
class VN_APPFW_API ProgressWait {
  public:
    /// Creates an inert scope: no host is marked.
    ProgressWait() noexcept = default;

    /**
     * @brief Takes over a waiting scope; the source becomes inert.
     *
     * @param other Scope to take over.
     */
    ProgressWait(ProgressWait&& other) noexcept;

    /**
     * @brief Ends the current wait if any, then takes over another scope.
     *
     * @param other Scope to take over; the source becomes inert.
     * @return Reference to this scope.
     */
    ProgressWait& operator=(ProgressWait&& other) noexcept;

    ProgressWait(const ProgressWait&) = delete;
    ProgressWait& operator=(const ProgressWait&) = delete;

    /**
     * @brief Ends the wait if this scope still holds one.
     */
    ~ProgressWait();

  private:
    friend class OperationProgress;

    /**
     * @brief Enters the wait on @p host; the host must outlive this scope.
     *
     * @param host Host to mark waiting; never null.
     */
    explicit ProgressWait(rptr<ProgressHost> host) noexcept;

    /// Ends the wait, leaving the scope inert.
    void end() noexcept;

    /// Host this scope marks waiting; null when inert.
    rptr<ProgressHost> host_{ nullptr };
};

/**
 * @brief The progress-reporting surface of ONE command execution.
 *
 * @details
 * - A command reports through this value, not through a ProgressHost: the host is the process registry entry - it
 *   registers for its lifetime, owns the foreground role and is read by presenters - while an execution may only
 *   report. Handing the narrow surface makes "a background task never touches the bar's host" structural instead of
 *   a convention (`G4`, `G12`).
 * - The value borrows what the execution reports into, and that is one of two things. A TASK execution OWNS its scale:
 *   it has a host, range() resets that host's scale, and the bar draws it while it runs. A STAGE execution owns a
 *   PORTION of an ancestor's scale: it has no host of its own, range() hands out that portion once, and its numbers
 *   advance the ancestor's bar inside that portion - so the bar stays continuous and the stage never becomes a task.
 * - **A command does not see which one it got.** scope(name, max), setLabel() and isObserved() mean the same thing in
 *   both modes; only where the numbers land differs. A command therefore moves from task to stage by changing the
 *   CALLER's `executeChild` overload, never its own body (`G4`). A helper that takes this value (`CommandProgress.hpp`'s
 *   `runOnWorker`) reads the same in both modes too.
 * - The value is inert when it has neither a host nor a portion: range() returns an empty ProgressRange, scope()
 *   returns an inactive ProgressScope and setLabel() does nothing, so a command keeps one code path whether or not it
 *   is observed (the same inert shape the progress primitives use).
 * - A background task's host is registered and listed but not on the foreground stack, so reporting through this
 *   surface reaches the task list and the badge and never the main bar.
 *
 * @note Copyable and cheap (two borrowed pointers); what they point at outlives every copy, because the
 *       CommandManager destroys the host after the execution frame that holds the context, and the portion lives in
 *       the frame of the execution that carved it.
 * @note A STAGE surface's range()/scope() are one-shot like every `ProgressRange`: the first call takes the portion and
 *       leaves the borrowed cell empty, so a second call reports nothing. That is the same rule a task's scale already
 *       follows (`base-progress.md` C3).
 */
class VN_APPFW_API OperationProgress {
  public:
    /**
     * @brief Constructs an unobserved progress surface.
     */
    OperationProgress() = default;

    /**
     * @brief Wraps the host of one execution that owns its whole scale.
     *
     * @param host Host of this execution; nullptr means "no observation".
     */
    explicit OperationProgress(rptr<ProgressHost> host) noexcept
      : host_(host)
    {}

    /**
     * @brief Wraps a portion of an ancestor's scale, borrowed from the frame that carved it.
     *
     * @details
     * - This is what `CommandExecutionContext::executeChild(name, args, portion)` builds for its child: the child
     *   reports into the ancestor's scale, and the ancestor's host is only the place the label is written.
     * - The cell is borrowed STORAGE, not a copy: the surface moves the range out of it, so the caller's cell is empty
     *   after the first range()/scope(). The creator keeps the cell alive for the child's whole execution.
     *
     * @param owner   Host whose scale holds the portion and whose label names the stage; nullptr means "no
     *                observation", which is what an unobserved parent hands down.
     * @param portion Cell holding the portion to report into; nullptr for a surface that owns its scale.
     */
    OperationProgress(rptr<ProgressHost> owner, progress::ProgressRange* portion) noexcept
      : host_(owner)
      , portion_(portion)
    {}

    /**
     * @brief Returns whether this execution has something to report into.
     *
     * @return true when the execution has a host of its own, or a portion of an ancestor's scale.
     */
    bool isObserved() const noexcept
    {
        return host_ != nullptr;
    }

    /**
     * @brief Returns the root range of THIS execution's scale.
     *
     * @details
     * - An execution that owns its scale resets it and returns the range covering the whole [0, 1]: the root of a new
     *   run.
     * - A STAGE execution returns the portion it was given instead, already positioned inside its owner's scale, and
     *   RESETS NOTHING - the owner's bar must not jump back because a stage started. The portion is one-shot.
     *
     * @return The root range, or this stage's portion; empty when the execution is not observed or the portion was
     *         already taken.
     */
    progress::ProgressRange range() const;

    /**
     * @brief Opens the top-level stage of this execution's scale, and names it.
     *
     * @details
     * - Own scale: the scale is reset and the scope covers all of it.
     * - A portion: the scope covers the portion and nothing is reset; the name is still written to the owner's label,
     *   because that is the line a presenter draws.
     *
     * @param name Stage name; empty leaves the current label alone.
     * @param max  Local range length.
     * @return The scope; inactive when the execution is not observed.
     */
    progress::ProgressScope scope(const String& name = {}, double max = 1.0) const;

    /**
     * @brief Sets the stage label of the host this execution reports into; a no-op when unobserved.
     *
     * @param label Stage label, may be empty.
     */
    void setLabel(const String& label) const;

    /**
     * @brief Marks the operation as WAITING for the user while the returned scope lives.
     *
     * @details
     * - Use it around a prompt or a picker await: waiting for the user is not progress, and presenters must not draw a
     *   bar with a cancel button that cannot answer the prompt. The host stays registered and keeps its slot, so the
     *   command gate is unaffected; the registry's presentation reads omit it while the scope lives.
     * - An unobserved execution (or a stage without an owner) replies with an inert scope.
     *
     * @return The RAII scope; inert when the execution is not observed.
     */
    [[nodiscard]] ProgressWait waiting() const;

  private:
    rptr<ProgressHost>    host_{ nullptr };
    progress::ProgressRange* portion_{ nullptr };
};

VN_APPFW_NS_END

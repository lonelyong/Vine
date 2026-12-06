#pragma once

#include "appfw_global.hpp"

#include <vine/String.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_APPFW_NS_BEGIN

class ProgressHost;

/**
 * @brief The progress-reporting surface of ONE command execution.
 *
 * @details
 * - A command reports through this value, not through a ProgressHost: the host is the process registry entry - it
 *   registers for its lifetime, owns the foreground role and is read by presenters - while an execution may only
 *   report. Handing the narrow surface makes "a background task never touches the bar's host" structural instead of
 *   a convention (`G4`, `G12`).
 * - The value borrows the host the CommandManager created for the execution. It is inert when that command is not
 *   LongRunning: range() returns an empty ProgressRange, scope() returns an inactive ProgressScope and setLabel()
 *   does nothing, so a command keeps one code path whether or not it is observed (the same inert shape the progress
 *   primitives use).
 * - A background task's host is registered and listed but not on the foreground stack, so reporting through this
 *   surface reaches the task list and the badge and never the main bar.
 *
 * @note Copyable and cheap (one borrowed pointer); the host outlives every copy, because the CommandManager destroys
 *       it after the execution frame that holds the context.
 */
class VN_APPFW_API OperationProgress {
  public:
    /**
     * @brief Constructs an unobserved progress surface.
     */
    OperationProgress() = default;

    /**
     * @brief Wraps the host of one execution.
     *
     * @param host Host of this execution; nullptr means "no observation".
     */
    explicit OperationProgress(ProgressHost* host) noexcept
      : host_(host)
    {}

    /**
     * @brief Returns whether this execution has a host to report into.
     *
     * @return true when the execution is LongRunning and was given a host.
     */
    [[nodiscard]] bool isObserved() const noexcept
    {
        return host_ != nullptr;
    }

    /**
     * @brief Resets the execution's scale and returns the root range covering the whole [0, 1] scale.
     *
     * @return The root range; empty when the execution is not observed.
     */
    [[nodiscard]] progress::ProgressRange range() const;

    /**
     * @brief Creates the top-level scope covering the whole scale, and names the stage it starts.
     *
     * @param name Stage label; empty leaves the current label alone.
     * @param max  Local range length.
     * @return The scope; inactive when the execution is not observed.
     */
    [[nodiscard]] progress::ProgressScope scope(const String& name = {}, double max = 1.0) const;

    /**
     * @brief Sets the stage label; a no-op when the execution is not observed.
     *
     * @param label Stage label, may be empty.
     */
    void setLabel(const String& label) const;

  private:
    ProgressHost* host_{ nullptr };
};

VN_APPFW_NS_END

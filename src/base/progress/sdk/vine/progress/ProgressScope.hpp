#pragma once

#include "progress_global.hpp"

#include <string>

VN_PROGRESS_NS_BEGIN

class ProgressIndicator;
class ProgressRange;

/**
 * @brief An active progress stage.
 *
 * @details
 * - A scope maps its local range [0, max] onto a portion of the global progress scale taken from a
 *   ProgressRange. Steps are allocated with next(), and the scope advances the indicator to its end when
 *   completed or destroyed.
 * - An empty scope is not attached to any indicator and safely performs no reporting.
 * - One scope belongs to one thread: next() mutates its accounting. Several scopes may report into the same
 *   indicator concurrently once each has been carved, which is the shape to use for parallel work.
 * - A scope carries its stage's NAME: that is the stage's identity, readable through name() and, for a nested stage,
 *   reachable through parent(). The LABEL a presenter draws is a different fact - the bar's current text, which may
 *   move while the scope does not outlive the read - and it lives on the host that owns the scope; appfw writes both
 *   from one argument when it opens a stage (`ProgressHost::scope()`).
 *
 * @warning
 * - The scope holds a BORROWED indicator: it must be destroyed before that indicator, and a range handed out by
 *   next() must be destroyed before the scope.
 */
class VN_PROGRESS_API ProgressScope {
  public:
    friend class ProgressIndicator;
    friend class ProgressRange;

  public:
    /**
     * @brief Creates a detached scope that reports nothing.
     *
     * @details
     * - The scope is inactive for its whole lifetime: being neither movable nor assignable, it never takes a
     *   range over, so every operation on it is a no-op.
     */
    ProgressScope();

    /**
     * @brief Takes over a range and maps its local [0, max] scale onto it.
     *
     * @details
     * - The range is consumed: it is left empty, because this scope now owns the reporting obligation.
     * - An empty range - default-constructed or moved-from - yields an inactive scope that reports nothing.
     *
     * @param range Portion of the global scale to drive; consumed.
     * @param name  The stage's name; empty when it has none.
     * @param max   Local range length.
     */
    explicit ProgressScope(ProgressRange&& range, const std::string& name = {}, double max = 1.0);

    ~ProgressScope();

    ProgressScope(const ProgressScope&)            = delete;
    ProgressScope& operator=(const ProgressScope&) = delete;
    ProgressScope(ProgressScope&&)                 = delete;
    ProgressScope& operator=(ProgressScope&&)      = delete;

  public:
    /**
     * @brief Allocates the next step and hands out the range covering it.
     *
     * @details
     * - The returned range reports the step when it is completed or destroyed, so the statement
     *   `scope.next(1);` reports it immediately: place the call after the work if the bar must not run ahead.
     * - Ignoring the result is the common case and is not an error; the temporary reports on the same line.
     * - A step that would pass the stage's end is clamped to the remainder: the stage reports exactly what it
     *   owns and never spends a later stage's share, whatever the caller's count turned out to be.
     *
     * @param step Local step size, in [0, max]; a larger value reports the remainder only.
     * @return The range covering the step, or an empty range if the scope is inactive, the stage is already
     *         complete, or the step does not advance the progress.
     */
    ProgressRange next(double step = 1.0);

    /**
     * @brief Returns whether the user requested a break.
     *
     * @return true if the operation should stop.
     */
    bool isCancelled() const;

    /**
     * @brief Returns whether the scope is attached to an indicator.
     *
     * @return true if the scope is active.
     */
    bool isActive() const;

    /**
     * @brief Returns the current position in the local progress range.
     *
     * @return Local position in [0, localLength()]; an inert scope reports 0, because it has no stage to be inside of.
     */
    double localPos() const;

    /**
     * @brief Returns the length of the local progress range.
     *
     * The local range always starts at zero, so its length equals its upper
     * bound.
     *
     * @return The scope's local length; 0 for an inert scope.
     */
    double localLength() const;

    /**
     * @brief Returns the length of the global scale covered by this scope.
     *
     * @return Global length in [0, 1]; 0 for an inert scope.
     */
    double globalLength() const;

    /**
     * @brief Returns the stage's name.
     *
     * @details
     * - The name is the stage's identity, not the text a presenter is showing: the bar's label is state of the
     *   operation and may move while this name stays fixed (`ProgressScope.hpp` class note).
     * - A nested stage's name plus parent() is what a breadcrumb ("Import > Decode") is built from.
     *
     * @return The stage name; empty when the stage was opened without one.
     */
    const std::string& name() const;

    /**
     * @brief Returns the parent scope.
     *
     * @return The parent stage, or nullptr for the root scope.
     */
    const ProgressScope* parent() const;

    /**
     * @brief Returns the attached progress indicator.
     *
     * @return The indicator, or nullptr if none is attached.
     */
    ProgressIndicator* indicator() const;

    /**
     * @brief Completes the scope and advances the indicator to its end.
     */
    void complete();

  private:
    explicit ProgressScope(ProgressIndicator* indicator);

    double localToGlobal(double value) const;

    ProgressIndicator* indicator_{ nullptr };

    const ProgressScope* parent_{ nullptr };

    std::string name_;

    double start_{ 0.0 };

    double global_length_{ 1.0 };

    double local_length_{ 1.0 };

    double local_pos_{ 0.0 };

    bool active_{ false };
};

VN_PROGRESS_NS_END

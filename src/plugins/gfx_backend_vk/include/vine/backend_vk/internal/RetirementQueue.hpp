#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <vine/backend_vk/internal/SubmissionTimeline.hpp>
#include <vine/backend_vk/backend_vk_global.hpp>

/**
 * @brief Deferred destruction: "release this when the timeline says the GPU is past it".
 *
 * @details
 * - WHAT THIS IS NOT. It is not ownership. The BACKEND owns every resource (its own target and content tables);
 *   this queue owns only the DECISION
 *   to destroy one, and only for the window in which the GPU may still be reading it. That split is deliberate: a
 *   dependency graph (who names whose view) and a destruction schedule (how long the GPU may still hold a reference)
 *   are two different questions with two different lifetimes - the graph lives inside a frame, the schedule spans
 *   frames - and a single type answering both becomes the object nobody dares change.
 * - THE TWO WAYS A RESOURCE DIES, and why only one of them is here:
 *   - destructive teardown (a session replaced, a target released): the object may be named by a command buffer that
 *     is in flight right now, so the device is idled and that idle is COUNTED. That path belongs to the owner's own
 *     tables, and the count is what keeps it honest - see deviceWaits().
 *   - replacement (a resize re-points a descriptor, a revision replaces an image view): nothing is really gone, so idling
 *     the device would be pure loss. The object is parked here instead, and released once the timeline says the slot
 *     that recorded it has been recycled.
 * - ORDER MATTERS AT BOTH ENDS. Park BEFORE the frame's advance (pushing an object that was already releasable would
 *   release it a frame early, which is how an object once died under a submitted command buffer), and advance as
 *   the LAST step of a committed frame. Both rules are here as the documented contract of retire()/advance(); the
 *   frame's own order is the executor's to keep.
 * - DATED AGAINST THE SUBMISSION SEQUENCE, NOT A FRAME NUMBER (see SubmissionTimeline): what a park waits for is "every
 *   submission that could name this object is complete", and a submission is numbered when the command buffer is
 *   handed to the queue rather than when its frame body started. The two are different on a device with several
 *   drivers, which is exactly where the older frame-number dating stalled.
 */
VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The park queue (see the file note for what it owns and the two rules that order it).
 */
class VN_BACKEND_VK_API RetirementQueue {
  public:
    /**
     * @brief What the queue runs when a resource's turn comes: the release act, handed the submission timeline it was
     *        reached at.
     *
     * @details
     * - WHY THE TIMELINE IS A PARAMETER: a release act may find that something still names the object (a frame body
     *   that has not ended, a value a host holds) and ask for ANOTHER window. Re-parking needs the submission
     *   timeline, and the queue runs its callbacks under the caller's timeline lock - so handing it in is what keeps
     *   that act lock-free.
     * - NULL MEANS TEARDOWN: `releaseAll()` is emptying the queue because the device is going away; nothing may be
     *   parked again, so the act runs the release itself.
     */
    using ReleaseFn = std::function<void(const SubmissionTimeline*)>;

  public:
    /** @brief Creates a queue whose parking window is derived from @p slots.
     *
     * A session that could not learn the count passes 0, which DISABLES parking: see parkingAvailable().
     *
     * @param slots Command-buffer slots in flight as the session probed them, or 0 when unknown.
     */
    explicit RetirementQueue(std::uint32_t slots);

    /** @brief Parks @p release until the device has proven every submission that could still need it.
     *
     * @details
     * - Call it during the frame that replaces the object, before advance() of that same frame.
     *
     * @param timeline The device's submission timeline the park is dated against.
     * @param release Release act, run later; empty is ignored.
     * @return true when the object was parked; false when parking is unavailable (see parkingAvailable()), in which
     *         case the caller must release it under a COUNTED device wait instead - the object has no safe window
     *         without the evidence.
     */
    [[nodiscard]] bool retire(const SubmissionTimeline& timeline, ReleaseFn release);

    /** @brief Sets the parking window, once the session learns how many frames may be in flight.
     *
     * @details
     * - In place, and not by constructing a new queue: this object also counts the device idles the destructive paths
     *   took, and a session that replaced it when it learned its count would silently reset those numbers (the point
     *   of counting them is that they cannot be lost on the way).
     *
     * @param slots Slots in flight, or 0 when the session could not learn them (parking stays off).
     */
    void setSlots(std::uint32_t slots) noexcept;

    /** @brief Gets whether parking is available at all.
     *
     * @details
     * - False when the session could not learn how many frames may be in flight. A parking window guess that is too
     *   short destroys an object a submitted command buffer still names, so the honest answer to "we do not know" is
     *   to idle the device (and count it) rather than to park.
      *
      * @return True when parking is available; false when parking is disabled because the session could not learn the in-flight count.
     */
    bool parkingAvailable() const noexcept;

    /** @brief Runs every parked release whose turn has come.
     *
     * @details
     * - The frame's last step. Releases run AFTER the queue was compacted, so a release callback that parks something
     *   new cannot invalidate the iteration it is running inside.
     * - THE DUE LIST IS REUSED between frames, so a frame that releases several parked objects allocates no scratch
     *   vector. A callback may park (see retire) but must not re-enter advance while it runs.
     *
     * @param timeline The device's submission timeline, whose completed watermark decides what is due.
     */
    void advance(const SubmissionTimeline& timeline);

    /** @brief Runs every parked release NOW, whatever its turn was.
     *
     * @details
     * - IT IS THE TEARDOWN VERB. Parking exists to wait for the evidence that no submitted frame can still name the
     *   object; a device being torn down has idled its queue, which is that evidence for every object at once, and
     *   nothing will be submitted again. A device that skipped this would leak every object a release had parked.
     * - It counts like advance() does, so `released()` stays "how many objects this queue let go".
     *
     * @warning Not a frame verb. Calling it while a frame is in flight destroys objects a submitted command buffer
     *          still names - the one direction this queue exists to make impossible.
     */
    void releaseAll();

    /**
     * @brief Gets the number of command-buffer slots the parking window is derived from.
     *
     * @return The number of command-buffer slots the parking window is derived from.
     */
    std::uint32_t slots() const noexcept;

    /**
     * @brief Gets the submission a park made right now would be released at.
     *
     * @param timeline Device submission timeline the release point is dated against.
     * @return The submission sequence at which a park made right now would be released.
     */
    std::uint64_t retirePoint(const SubmissionTimeline& timeline) const noexcept;

    /**
     * @brief Gets how many objects are parked.
     *
     * @return The number of parked objects.
     */
    std::size_t pending() const noexcept;

    /**
     * @brief Gets how many objects have been released.
     *
     * @return The number of objects released.
     */
    std::size_t released() const noexcept;

    /** @brief Gets how many counted device waits have been taken.
     *
     * @details
     * - The judge of the "no device wait on a frame-assembly path" invariant: this queue exists to avoid those waits,
     *   so a frame that raises it is doing the thing the queue was built to prevent.
     * - Host verbs that must stop the device count here too: an unreleasable object (see the file note), and a
     *   readback waiting for the frames in flight - "the host stopped the device" has one number wherever it happened.
      *
      * @return The number of counted device waits taken.
     */
    std::size_t deviceWaits() const noexcept;

    /** @brief Records that the device was waited for.
     *
     * Called by the destructive paths (session teardown, target release) and by a readback's wait for the frames in
     * flight - never by parking, and never on a frame-assembly path.
     */
    void noteDeviceWait() noexcept;


  private:
    struct Entry {
        std::uint64_t retire_at{ 0 }; // First completed submission at which the object is safe to release.
        ReleaseFn     release;        // What to run then.
    };

    std::uint32_t      slots_{ 0 }; // 0 = the session never learned the count: parking is off.
    std::vector<Entry> parked_;
    /// Scratch storage for the entries due in one advance() call; keeps capacity across frames (see advance).
    std::vector<Entry> due_{};
    std::size_t        released_{ 0 };
    std::size_t        device_waits_{ 0 };
};

VN_BACKEND_VK_NS_END

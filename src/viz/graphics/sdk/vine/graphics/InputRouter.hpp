#pragma once
#include "graphics_global.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

#include <vine/Ptr.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "Tool.hpp"

VN_GRAPHICS_NS_BEGIN

class CameraManipulator;
class ViewInputRegion;

/**
 * @brief Decides which handler one press belongs to, owns the capture until its release, and keeps navigation the
 *        standing fallback.
 *
 * @details
 * - FOUR FACTS, FOUR OWNERS (`G1` `G2`): `base/window` states the events; this router decides ROUTING (which handler
 *   a press belongs to, and therefore which one receives the rest of the gesture); a `Tool` or `ViewInputRegion` says
 *   what a gesture MEANS; `Picker` answers what is under a pixel. The view owns the result and any selection. Those
 *   change for different reasons, and only the last two are the product's business.
 * - OWNERSHIP IS PER BUTTON (`G1` `G3` `G12`): every press is handed to exactly one handler, and that button's
 *   release - with the motion of the gesture it belongs to - returns to the same handler. A press inside the view's
 *   transient view input-region candidate (`pushEvent(event, region)`) is offered to that region first; otherwise the active
 *   tool is offered it. Its `Tool::Claim` decides the owner, and the router then applies the same rule for every
 *   click-like handler instead of each one copying a distance test:
 *   - `Claim::OnPress`: the button is captured. The handler (tool or region) receives every move and the release, and
 *     navigation receives nothing until that gesture ends (one gesture, one owner); a captured tool also gets the
 *     wheel.
 *   - `Claim::OnRelease`: the button is provisional. A release within #kClickSlopPixels of it is the handler's click;
 *     the first move beyond that distance cancels the pending gesture (`Tool::CancelReason::Abandoned`) and hands the
 *     drag to navigation, replayed from the press pixel - so the gesture the user made is exactly the one navigation
 *     sees (`OrbitCameraManipulator` reads absolute positions).
 *   - `Claim::None`: the button is navigation's immediately - and `Nobody`'s when there is no manipulator, because a
 *     held button is a drag either way.
 * - A PRESS AND ITS RELEASE NEVER CROSS OWNERS (`G4`): the owner is recorded PER BUTTON, so a navigation drag on one
 *   button and a tool/region gesture on another can be in flight together, and each release goes back to the handler
 *   that was told about its press - neither swallows the other's release. A press nobody accepted is still a held button, so it
 *   is never offered to the tool as hover. `cancelGesture()` is the one door that ends both kinds of drag.
 * - THE SLOP LIVES HERE (`G1`): "a drag is not a click" is a routing rule every click-like tool shares, so it is one
 *   constant beside the arbitration instead of a number copied into each tool.
 * - THE MANIPULATOR IS BORROWED AND MAY BE NULL: null is "nobody navigates", which is what a view without a
 *   manipulator means; every event the tool declines is then a no-op.
 * - A GESTURE ENDS EXACTLY ONCE (`G3` `G4`): `onRelease` or `onCancel(reason)` - never both, never neither. Escape is
 *   the one key this type interprets, because it terminates a gesture the router is holding; every other key is
 *   offered to the tool and then forwarded unchanged.
 * - A VIEW INPUT REGION IS A TRANSIENT CANDIDATE, NOT A REGISTRATION (`G1` `G14`): `SceneView` owns the attached
 *   navigation chrome and passes its `ViewInputRegion` half as the transient candidate of each mouse event
 *   (`pushEvent(event, region)`). The router keeps no region slot, context or activation: it remembers a region only
 *   as the current hover target or as the owner of an in-flight gesture, and `withdrawRegion()` lets the view clear
 *   that runtime state before detaching. Tool and region share one gesture state (`GestureKind::Tool`/`Region` with
 *   pending/captured owners).
 * - HOVER IS THE SAME MOVE EVENT WITHOUT A BUTTON (`G1`, `2.10`): a button-less move reaches the transient region
 *   candidate when the pointer is inside its area, otherwise the active tool and then the manipulator, and only while
 *   NO BUTTON IS DOWN. A press clears the current region hover target. "Uncaptured" is a statement about the pointer,
 *   not about who owns the press: a press nobody owns (no manipulator, or one a tool declined with no fallback) is
 *   still a drag, and offering its motion as hover would let a tool paint under a pressed pointer. There is no hover
 *   event type.
 *
 * @warning
 * - THE DESTRUCTOR REPORTS NOTHING (`R4`, the callback-lifetime rule): this type borrows the tool and any transient
 *   region it saw, so destroying the router - or the view that embeds it - calls no handler method. An owner with an
 *   activation or region attachment to end deactivates the tool or withdraws the region itself, while every
 *   participant is still whole.
 * - A HANDLER'S CALLBACK (TOOL OR REGION) MUST NOT CALL BACK INTO THIS ROUTER: a gesture ends by RETURNING from the
 *   call it was given, not by re-entering (a re-entered press would be arbitrated against a gesture that is still
 *   being ended).
 *
 * @note
 * - A PICK IS NOT HERE: a tool asks `ToolContext::picker()`, so this type carries no camera and no scene.
 * - SELECTION IS NOT ROUTING: what a picked element means (the selected set, the highlight) is business, and the
 *   framework deliberately has no opinion (`graphics-scene.md` §2.6).
 * - THE ROUTER IS THE VIEW'S CHANNEL (`P7`): a host swaps the manipulator, activates a tool or attaches navigation
 *   chrome through `SceneView`, never constructs a second router beside `SceneView::inputRouter()`.
 */
class VN_GRAPHICS_API InputRouter {
  public:
    /// How far (in the events' unit, summed over both axes) a release-claimed press may travel and still be a click.
    static constexpr double kClickSlopPixels = 4.0;

  public:
    /** @brief Builds a router with no manipulator (every event it declines is a no-op until one is set). */
    InputRouter() = default;

    /** @brief Builds a router that routes the presses a tool declines to @p manipulator (borrowed).
     *
     * @param manipulator Fallback manipulator to call, or null.
     */
    explicit InputRouter(rptr<CameraManipulator> manipulator) noexcept
      : manipulator_(manipulator)
    {}

  public:
    /** @brief Sets the fallback manipulator this router calls (borrowed; null silences navigation).
     *
     * @param manipulator Manipulator to call, or null.
     */
    void setManipulator(rptr<CameraManipulator> manipulator) noexcept
    {
        manipulator_ = manipulator;
    }

    /** @brief Gets the fallback manipulator this router calls.
     *
     * @return The manipulator, or null (see N3).
     */
    rptr<CameraManipulator> manipulator() const noexcept
    {
        return manipulator_;
    }

    /**
     * @brief Activates @p tool on this router: ends the previous activation first, then reports the new one.
     *
     * @details
     * - ORDER IS THE RULE (`C1` `C5`): a gesture running on the previous tool is cancelled
     *   (`Tool::CancelReason::Replaced`), the previous tool is deactivated, and only then is @p tool activated - so no
     *   moment exists in which two tools believe they are active. The button that armed the old gesture stays DOWN and
     *   owned by nobody, so the swap does not turn a held pointer into a hover.
     * - Activating the pair that is already active is a no-op, so an owner may call it on every rebuild.
     * - A null @p tool deactivates whatever is active (the same request as deactivateTool(), since a null tool cannot
     *   be made active). A non-null tool needs the live context it reads (`N7`); passing no context is a caller
     *   contract violation, not a runtime refusal.
     *
     * @param tool    Tool to activate (borrowed; it outlives the activation - see `N2`), or null to deactivate.
     * @param context Live queries answered by the view that owns @p tool (borrowed; valid for the activation); required
     *                when @p tool is non-null.
     * @throws std::invalid_argument when @p tool is non-null and @p context is null; any earlier activation is left
     *         alone.
     */
    void activateTool(rptr<Tool> tool, rptr<ToolContext> context);

    /**
     * @brief Deactivates the active tool, cancelling a running gesture first (`Tool::CancelReason::Deactivated`).
     *
     * @details
     * - Deactivating without a gesture is not a cancel (`C5`): only a gesture that was running gets a terminal call.
     * - The owner calls this while the tool and its result channel are both alive (the callback-lifetime rule).
     */
    void deactivateTool();

    /**
     * @brief Gets the active tool, or null when this view has none (navigation only).
     *
     * @return The active tool, or null when this view has none (navigation only).
     */
    rptr<Tool> tool() const noexcept
    {
        return tool_;
    }

    /**
     * @brief Ends a running gesture with @p reason, reporting nothing else.
     *
     * @details
     * - This is the door a HOST uses for causes the event vocabulary cannot state: a surface that lost focus
     *   (`FocusLost`), a document whose content was replaced (`ContentChanged`). Nothing is committed.
     * - The active tool or region gesture gets its one `onCancel(reason)`, and every navigation drag in flight is ended
     *   by handing the manipulator the release it will never receive - which is what keeps it from steering the camera
     *   on later hover moves.
     * - A cancel also FORGETS the pointer state: the host is saying it no longer knows which buttons are down, and a
     *   hover switched off forever waiting for a release that may never arrive would be the worse answer.
     *
     * @param reason Why the gesture ended; `FocusLost` is the host's default.
     */
    void cancelGesture(Tool::CancelReason reason = Tool::CancelReason::FocusLost);

    /**
     * @brief Gets whether a tool gesture is in flight (captured, or armed as a click).
     *
     * @return True when a tool gesture is in flight (captured, or armed as a click).
     */
    bool isGestureRunning() const noexcept
    {
        return gesture_kind_ == GestureKind::Tool && gestureButton() != vn::windowing::MouseButton::None;
    }

    /**
     * @brief Gets whether a view input region owns a gesture in flight (captured, or armed as a click).
     *
     * @return true when the region gesture is pending or captured.
     */
    bool isRegionGestureRunning() const noexcept
    {
        return gesture_kind_ == GestureKind::Region && gestureButton() != vn::windowing::MouseButton::None;
    }

    /**
     * @brief Ends the gesture or hover this router still holds for @p region when its owner withdraws it.
     *
     * @details
     * - The view owns the region's attachment; the router holds no registration. This is the router forgetting runtime
     *   state that names @p region before the owner detaches or destroys it. If @p region owns a gesture, that gesture
     *   gets its one terminal `onCancel(reason)` and its held button becomes nobody's; if it owns hover,
     *   `onHoverLeave()` is called. The region candidate offered to later events is ignored.
     * - A router that holds neither state for @p region does nothing.
     *
     * @param region Region the caller is withdrawing (may be null; a null names nothing to forget).
     * @param reason Why an in-flight region gesture ends (default `Deactivated`).
     */
    void withdrawRegion(rptr<ViewInputRegion> region, Tool::CancelReason reason = Tool::CancelReason::Deactivated);

  public:
    /** @brief Routes a mouse event: no button is a move (or hover), a held button a press, a released one a release.
     *
     * @details
     * - @p region is the view's current transient input-region candidate, offered only while the pointer is inside its
     *   own area and no gesture is in flight: it precedes the active tool for hover/presses there and falls through
     *   elsewhere. The router stores a region only as the owner of an in-flight gesture or as the current hover
     *   target; persistent attachment belongs to the view (`SceneView::setNavigationChrome()`).
     *
     * @param event Event to route.
     * @param region Current view region candidate, or null when the view has none.
     */
    void pushEvent(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region = nullptr);

    /** @brief Routes a scroll (wheel) event: the captured gesture's, or navigation's when no gesture is captured.
     *
     * @param event Event to route.
     */
    void pushEvent(const vn::windowing::ScrollEvent& event);

    /** @brief Routes a key event: the tool sees it first, then an unconsumed Escape cancels, then navigation.
     *
     * @param event Event to route.
     */
    void pushEvent(const vn::windowing::KeyEvent& event);

  private:
    /**
     * @brief Which handler owns one button from its press until its release.
     *
     * @details
     * - OWNERSHIP IS PER BUTTON (`G1` `G12`): a press is handed to exactly one handler, and that button's release and
     *   the motion of its gesture return to the same handler. A navigation drag and a tool gesture therefore run
     *   together on different buttons without one swallowing the other's release.
     * - `Up` is "no press outstanding", so a held button always has an owner - `Nobody` included, because a press
     *   neither the tool nor navigation was told about is still a drag, never a hover (`C10`).
     * - At most ONE button is `GesturePending` / `GestureCaptured`: tool and region share one gesture at a time.
     */
    enum class ButtonOwner : std::uint8_t
    {
        Up,              ///< No press outstanding.
        Nobody,          ///< Down, and neither the tool/region nor navigation was told: a drag nobody steers.
        Navigation,      ///< The manipulator was told the press and will be told its release.
        GesturePending,  ///< The active gesture handler armed a click: release within slop is its click, travel is navigation's.
        GestureCaptured, ///< The active gesture handler owns the whole gesture: every move, the wheel and the release are its.
    };

    /// Which handler owns the one in-flight tool/region gesture (see gesture_kind_).
    enum class GestureKind : std::uint8_t
    {
        None,   ///< No tool or region gesture is in flight.
        Tool,   ///< The active tool owns the gesture.
        Region, ///< The transient input region candidate owns the gesture.
    };

    /// The buttons the ownership table holds (MouseButton::None .. XButton2); None's slot is never assigned.
    static constexpr std::size_t kButtonSlots = static_cast<std::size_t>(vn::windowing::MouseButton::XButton2) + 1u;

    /** @brief Gets the owner recorded for @p button (a button the pointer is not holding answers `Up`). */
    ButtonOwner owner(vn::windowing::MouseButton button) const noexcept;

    /** @brief Records @p owner for @p button. */
    void setOwner(vn::windowing::MouseButton button, ButtonOwner owner) noexcept;

    /** @brief Gets the button the in-flight tool/region gesture runs on, or `MouseButton::None`. */
    vn::windowing::MouseButton gestureButton() const noexcept;

    /** @brief Gets whether any button is held down, whoever owns it. */
    bool anyButtonDown() const noexcept;

    /** @brief Arbitrates a press: a view region inside its area first, then the tool, then the fallback manipulator. */
    void onPress(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region);

    /** @brief Delivers a release to the owner of its press, or drops it (nobody was told about that press). */
    void onRelease(const vn::windowing::MouseEvent& event);

    /** @brief Routes one button-less move: an armed click's travel, a captured gesture's motion, or hover. */
    void onMove(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region);

    /** @brief Ends the in-flight tool gesture (if the tool owns it) with @p reason; region and navigation are untouched. */
    void endToolGesture(Tool::CancelReason reason);

    /** @brief Records a press that armed a captured or release-claimed tool/region gesture. */
    void startGesture(GestureKind kind, rptr<ViewInputRegion> region, const vn::windowing::MouseEvent& event, ButtonOwner owner);

    /** @brief Delivers a release to the active gesture handler (the captured or click-terminating path). */
    void deliverGestureRelease(const vn::windowing::MouseEvent& event);

    /** @brief Ends the in-flight gesture (tool or region) with @p reason; navigation is untouched. */
    void endGesture(Tool::CancelReason reason);

    /** @brief Hands navigation the release it will never receive, for every button it owns. */
    void endNavigationDrags();

    /** @brief Turns an armed click into navigation's drag: cancel the gesture handler, then replay press and move. */
    void abandonPending(const vn::windowing::MouseEvent& event);

    /** @brief Invokes the active gesture handler's cancel callback (without touching owner state or kind). */
    void cancelGestureHandler(Tool::CancelReason reason);

    /** @brief Clears the in-flight gesture kind and its region pointer. */
    void clearGesture() noexcept;

    /** @brief Gets whether (@p x, @p y) lies beyond #kClickSlopPixels from the press that armed the gesture. */
    bool beyondSlop(double x, double y) const noexcept;

    /// The manipulator navigation's presses go to; borrowed, and it may be null (see N3).
    rptr<CameraManipulator> manipulator_ = nullptr;
    /// The tool this view activated; borrowed, and it outlives its activation (see N2).
    rptr<Tool> tool_ = nullptr;
    /// The live context the active tool reads; borrowed, valid for the activation (see N7).
    rptr<ToolContext> context_ = nullptr;
    /// Which handler owns the in-flight gesture (None: no tool/region gesture); see GestureKind.
    GestureKind gesture_kind_ = GestureKind::None;
    /// The region candidate that owns the in-flight gesture; borrowed, null unless gesture_kind_ is Region.
    rptr<ViewInputRegion> gesture_region_ = nullptr;
    /// The region currently receiving hover; borrowed routing state, null when the pointer is not over region.
    rptr<ViewInputRegion> hovered_region_ = nullptr;
    /// Who owns each held button, one slot per button: the whole routing state (see ButtonOwner).
    std::array<ButtonOwner, kButtonSlots> buttons_{};
    /// The press that armed the gesture: its pixel is what an abandoned click is replayed from.
    vn::windowing::MouseEvent press_{};
    /// The last pointer position, so a lost surface can hand navigation the release it will never receive.
    double last_x_ = 0.0;
    double last_y_ = 0.0;
};

VN_GRAPHICS_NS_END

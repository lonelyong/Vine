#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/raw_ptr.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "Tool.hpp"

VN_GRAPHICS_NS_BEGIN

class CameraManipulator;

/**
 * @brief Decides which handler one press belongs to, owns the capture until its release, and keeps navigation the
 *        standing fallback.
 *
 * @details
 * - FOUR FACTS, FOUR OWNERS (`G1` `G2`): `base/window` states the events; this router decides ROUTING (which handler
 *   a press belongs to, and therefore which one receives the rest of the gesture); a `Tool` says what a gesture
 *   MEANS; `Picker` answers what is under a pixel. The view owns the result and any selection. Those change for
 *   different reasons, and only the last two are the product's business.
 * - ARBITRATION IS ONE SMALL STATE VALUE (`G3` `G10`): a press is offered to the active tool first, its `Tool::Claim`
 *   decides the owner, and the router then applies the same rule for every click-like tool instead of each one
 *   copying a distance test:
 *   - `Claim::OnPress`: the press is captured. The tool receives every move, the release and the wheel; navigation
 *     receives nothing until that button releases (one gesture, one owner). A press of another button meanwhile is
 *     ignored.
 *   - `Claim::OnRelease`: the press is provisional. A release within #kClickSlopPixels of it is the tool's click; the
 *     first move beyond that distance cancels the pending gesture (`Tool::CancelReason::Abandoned`) and hands the
 *     drag to navigation, replayed from the press pixel - so the gesture the user made is exactly the one navigation
 *     sees (`OrbitCameraManipulator` reads absolute positions).
 *   - `Claim::None`: the press is navigation's immediately.
 * - THE SLOP LIVES HERE (`G1`): "a drag is not a click" is a routing rule every click-like tool shares, so it is one
 *   constant beside the arbitration instead of a number copied into each tool.
 * - THE MANIPULATOR IS BORROWED AND MAY BE NULL: null is "nobody navigates", which is what a view without a
 *   manipulator means; every event the tool declines is then a no-op.
 * - A GESTURE ENDS EXACTLY ONCE (`G3` `G4`): `onRelease` or `onCancel(reason)` - never both, never neither. Escape is
 *   the one key this type interprets, because it terminates a gesture the router is holding; every other key is
 *   offered to the tool and then forwarded unchanged.
 * - HOVER IS THE SAME MOVE EVENT WITHOUT A BUTTON (`G1`, `2.10`): a button-less move reaches the active tool and then
 *   the manipulator, and only while NO BUTTON IS DOWN. "Uncaptured" is a statement about the pointer, not about who
 *   owns the press: a press nobody owns (no manipulator, or one a tool declined with no fallback) is still a drag,
 *   and offering its motion as hover would let a tool paint under a pressed pointer. There is no hover state and no
 *   second event type.
 *
 * @warning
 * - THE DESTRUCTOR REPORTS NOTHING (`R4`, the callback-lifetime rule): this type borrows the tool, so destroying the
 *   router - or the view that embeds it - calls no tool method. An owner with an activation to end deactivates the
 *   tool itself, while every participant is still whole.
 * - A TOOL'S CALLBACK MUST NOT CALL BACK INTO THIS ROUTER: a gesture ends by RETURNING from the call it was given,
 *   not by re-entering (a re-entered press would be arbitrated against a gesture that is still being ended).
 *
 * @note
 * - A PICK IS NOT HERE: a tool asks `ToolContext::picker()`, so this type carries no camera and no scene.
 * - SELECTION IS NOT ROUTING: what a picked element means (the selected set, the highlight) is business, and the
 *   framework deliberately has no opinion (`graphics-scene.md` §2.6).
 * - THE ROUTER IS THE VIEW'S CHANNEL (`P7`): a host swaps the manipulator or activates a tool, never constructs a
 *   second router beside `SceneView::inputRouter()`.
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
    explicit InputRouter(raw_ptr<CameraManipulator> manipulator) noexcept
      : manipulator_(manipulator)
    {}

  public:
    /** @brief Sets the fallback manipulator this router calls (borrowed; null silences navigation).
     *
     * @param manipulator Manipulator to call, or null.
     */
    void setManipulator(raw_ptr<CameraManipulator> manipulator) noexcept
    {
        manipulator_ = manipulator;
    }

    /** @brief Gets the fallback manipulator this router calls.
     *
     * @return The manipulator, or null (see N3).
     */
    [[nodiscard]] raw_ptr<CameraManipulator> manipulator() const noexcept
    {
        return manipulator_;
    }

    /**
     * @brief Activates @p tool on this router: ends the previous activation first, then reports the new one.
     *
     * @details
     * - ORDER IS THE RULE (`C1` `C5`): a gesture running on the previous tool is cancelled
     *   (`Tool::CancelReason::Replaced`), the previous tool is deactivated, and only then is @p tool activated - so no
     *   moment exists in which two tools believe they are active.
     * - Activating the pair that is already active is a no-op, so an owner may call it on every rebuild.
     * - A tool needs the live context it reads (`N7`); a null @p tool deactivates whatever is active, and a null
     *   @p context is ignored rather than activating a tool that could answer nothing.
     *
     * @param tool    Tool to activate (borrowed; it outlives the activation - see `N2`).
     * @param context Live queries answered by the view that owns @p tool (borrowed; valid for the activation).
     */
    void activateTool(raw_ptr<Tool> tool, raw_ptr<ToolContext> context);

    /**
     * @brief Deactivates the active tool, cancelling a running gesture first (`Tool::CancelReason::Deactivated`).
     *
     * @details
     * - Deactivating without a gesture is not a cancel (`C5`): only a gesture that was running gets a terminal call.
     * - The owner calls this while the tool and its result channel are both alive (the callback-lifetime rule).
     */
    void deactivateTool();

    /** @brief Gets the active tool, or null when this view has none (navigation only). */
    [[nodiscard]] raw_ptr<Tool> tool() const noexcept
    {
        return tool_;
    }

    /**
     * @brief Ends a running gesture with @p reason, reporting nothing else.
     *
     * @details
     * - This is the door a HOST uses for causes the event vocabulary cannot state: a surface that lost focus
     *   (`FocusLost`), a document whose content was replaced (`ContentChanged`). Nothing is committed.
     * - The tool's gesture gets `Tool::onCancel(reason)`. When no tool gesture is running, a navigation drag in
     *   flight is ended instead by handing the manipulator the release it will never receive - which is what keeps it
     *   from steering the camera on later hover moves.
     * - A cancel also FORGETS the pointer state: the host is saying it no longer knows which buttons are down, and a
     *   hover switched off forever waiting for a release that may never arrive would be the worse answer.
     *
     * @param reason Why the gesture ended; `FocusLost` is the host's default.
     */
    void cancelGesture(Tool::CancelReason reason = Tool::CancelReason::FocusLost);

    /** @brief Gets whether a tool gesture is in flight (captured, or armed as a click). */
    [[nodiscard]] bool isGestureRunning() const noexcept
    {
        return gesture_ != Gesture::None;
    }

  public:
    /** @brief Routes a mouse event: no button is a move (or hover), a held button a press, a released one a release.
     *
     * @param event Event to route.
     */
    void pushEvent(const vn::windowing::MouseEvent& event);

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
    /// Which handler owns the press in flight. Navigation's press is not a state here: it is "no gesture, buttons down".
    enum class Gesture : std::uint8_t
    {
        None,     ///< No tool gesture: a press is arbitrated, hover is offered, navigation steers its own drag.
        Pending,  ///< A release-claimed press: still a click until it travels beyond the slop.
        Captured, ///< A press-claimed gesture: the tool receives every move and the release.
    };

    /** @brief Arbitrates a press: the tool first (its claim decides), then the fallback manipulator. */
    void onPress(const vn::windowing::MouseEvent& event);

    /** @brief Delivers a release to whoever owns the press it belongs to, or drops it (nobody was told about it). */
    void onRelease(const vn::windowing::MouseEvent& event);

    /** @brief Ends the TOOL's gesture (if one is running) with @p reason; navigation is untouched. */
    void endToolGesture(Tool::CancelReason reason);

    /** @brief Turns an armed click into navigation's drag: cancel the tool, then replay press and move. */
    void abandonPending(const vn::windowing::MouseEvent& event);

    /** @brief Gets whether (@p x, @p y) lies beyond #kClickSlopPixels from the press that armed the gesture. */
    [[nodiscard]] bool beyondSlop(double x, double y) const noexcept;

    /// The manipulator navigation's presses go to; borrowed, and it may be null (see N3).
    raw_ptr<CameraManipulator> manipulator_ = nullptr;
    /// The tool this view activated; borrowed, and it outlives its activation (see N2).
    raw_ptr<Tool> tool_ = nullptr;
    /// The live context the active tool reads; borrowed, valid for the activation (see N7).
    raw_ptr<ToolContext> context_ = nullptr;
    /// Which handler owns the press in flight (see Gesture).
    Gesture gesture_ = Gesture::None;
    /// The button whose press armed the gesture in flight: the only one that may end it.
    vn::windowing::MouseButton gesture_button_ = vn::windowing::MouseButton::None;
    /// The press that armed the gesture: its pixel is what an abandoned click is replayed from.
    vn::windowing::MouseEvent press_{};
    /// Buttons the manipulator was told were pressed, one bit per button: only those get a release back.
    std::uint32_t navigating_buttons_ = 0u;
    /// Buttons the pointer holds down, one bit per button, whatever handler owns them: what "uncaptured" means for
    /// hover (`C10`), and the reason a press nobody owns is still not a hover.
    std::uint32_t buttons_down_ = 0u;
    /// The last pointer position, so a lost surface can hand navigation the release it will never receive.
    double last_x_ = 0.0;
    double last_y_ = 0.0;
};

VN_GRAPHICS_NS_END

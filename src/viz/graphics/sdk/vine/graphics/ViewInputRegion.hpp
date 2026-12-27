#pragma once
#include "graphics_global.hpp"

#include <vine/windowing/windowing_global.hpp>

#include "Tool.hpp"

VN_WINDOWING_NS_BEGIN
struct MouseEvent;
VN_WINDOWING_NS_END

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A persistent interactive region of a view: the input-layer participant that can outrank scene tools.
 *
 * @details
 * - INPUT ONLY: a `ViewInputRegion` owns an interactive area on a view and participates in the view's one input
 *   route. It knows nothing about navigation, cameras, passes, overlays or rendering; a HUD that draws chrome and a
 *   navigation control that orients a camera both get that from their own layers.
 * - OWNERSHIP AND LIFECYCLE: the view/composer owns the region, and `SceneView` offers its attached region to
 *   `InputRouter` as the transient candidate of each pointer event (`pushEvent(event, region)`). The router stores
 *   no registration, context or activation: it remembers a region only as the current hover target or as the owner
 *   of an in-flight gesture, and `withdrawRegion()` lets the owner clear that runtime state before detaching. The
 *   owner withdraws the region before the region or the view is destroyed.
 * - GESTURE PROTOCOL: while no gesture is in flight, a pointer inside `contains()` gives the region hover and gets a
 *   press offered before the active tool. Its `Tool::Claim` decides ownership (`OnPress` captures; `OnRelease` arms a
 *   click with the router's slop rule). A release-claimed click that travels beyond the slop is cancelled with
 *   `Abandoned` and replayed as a drag to the fallback handler, never to the active tool. Outside the area the route
 *   is unchanged.
 * - HOVER: a button-less move while no button is down calls `onMove()` when the pointer is inside the region;
 *   `onHoverLeave()` is called once when the pointer leaves, a press ends hover, or the owner withdraws the region.
 *
 * @note
 * - The view that attaches a region may give it a narrower role through its own interface (`ViewNavigationChrome`
 *   adds the view-navigation command binding); the router never sees those derived interfaces.
 */
class VN_GRAPHICS_API ViewInputRegion {
  public:
    /** @brief Destroys the region (the owner withdraws it first). */
    virtual ~ViewInputRegion();

  public:
    /**
     * @brief Tests whether @p x / @p y lie in this region's interactive area.
     *
     * @details
     * - Coordinates use the SAME pixel unit as the view's input events and its logical surface size (for the Qt host:
     *   logical pixels). A region that owns a rendered box converts to device pixels inside its own layout, never in
     *   the caller.
     *
     * @param x Pointer x in the view's input pixel unit.
     * @param y Pointer y in the view's input pixel unit.
     * @return true when the pointer is over this region's interactive area.
     */
    virtual bool contains(double x, double y) const = 0;

    /**
     * @brief Sees a press inside the area and answers who owns that button.
     *
     * @details
     * - Must not mutate state that a later drag would have to undo: under `Claim::OnRelease` the press may become a
     *   navigation drag (`P2`).
     *
     * @param event The press event (its button and position).
     * @return The claim for this press (see Tool::Claim).
     */
    virtual Tool::Claim onPress(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Sees a pointer move: hover while uncaptured, or motion while the region captured the press.
     *
     * @param event The move event.
     */
    virtual void onMove(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Commits the gesture with one terminal call.
     *
     * @param event The release event.
     */
    virtual void onRelease(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Ends a gesture that produced nothing: the other terminal call, exactly once per gesture.
     *
     * @param reason Why the gesture ended.
     */
    virtual void onCancel(Tool::CancelReason reason) = 0;

    /** @brief Clears any hover presentation when the pointer leaves, a press ends hover, or the owner withdraws it. */
    virtual void onHoverLeave()
    {}
};

VN_GRAPHICS_NS_END

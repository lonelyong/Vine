#pragma once
#include "graphics_global.hpp"

#include "ViewInputRegion.hpp"
#include "ViewOrientation.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief The view's navigation command surface, bound to navigation chrome while it is attached.
 *
 * @details
 * - A view answers navigation commands through this interface; `SceneView` supplies its live adapter, which forwards
 *   `orientTo()` to the view's current manipulator. The interface contains only what a navigation chrome may command
 *   of the view, not what the view's input route or rendering does.
 * - The view owns its implementation and keeps it valid for the whole attachment; `ViewNavigationChrome::onAttach()`
 *   receives it and `onDetach()` ends the borrow.
 */
class VN_GRAPHICS_API ViewNavigation {
  public:
    /** @brief Destroys the surface (implemented by the view that hosts the chrome). */
    virtual ~ViewNavigation();

  public:
    /**
     * @brief Asks the hosting view to orient its viewpoint to @p orientation.
     *
     * @details
     * - The view delegates to its current manipulator; a manipulator that does not implement orientation refuses.
     * - The call changes only the camera view's orientation through the manipulator's contract (the orbit centre,
     *   distance, projection and orthographic window are preserved by `OrbitCameraManipulator::orientTo()`).
     *
     * @param orientation The requested view orientation (see ViewOrientation).
     * @return true when the hosting manipulator accepted and applied the orientation.
     */
    virtual bool orientTo(const ViewOrientation& orientation) = 0;
};

/**
 * @brief Persistent view-owned navigation chrome: a `ViewInputRegion` that receives a view navigation command surface.
 *
 * @details
 * - TWO FACTS, TWO INTERFACES: `ViewInputRegion` carries the pointer area and gesture callbacks the input router sees;
 *   `ViewNavigationChrome` adds the view-attachment lifecycle and the navigation command surface. The input layer
 *   never includes `ViewOrientation` or knows that this region is navigation chrome.
 * - ATTACHMENT: `SceneView::setNavigationChrome()` owns the one attachment. It calls `onAttach()` with the view's
 *   live `ViewNavigation` before any pointer event reaches the chrome, offers the chrome's `ViewInputRegion` half to
 *   `InputRouter` as the transient candidate of each event, and on withdrawal clears routing state first
 *   (`InputRouter::withdrawRegion()`) and then calls `onDetach()`. The chrome is BORROWED: the owner withdraws it
 *   before either the chrome or the view is destroyed.
 * - The shipped implementation is `ViewCube`: it also owns its HUD scene, framing camera and hit testing.
 */
class VN_GRAPHICS_API ViewNavigationChrome : public ViewInputRegion {
  public:
    /** @brief Destroys the chrome (the owner withdraws it first). */
    ~ViewNavigationChrome() override;

  public:
    /**
     * @brief Receives the live view navigation surface while this chrome is attached.
     *
     * @param navigation Live navigation command surface, borrowed for the attachment.
     */
    virtual void onAttach(ViewNavigation& navigation) = 0;

    /** @brief Ends the attachment: drops any reference to the navigation surface and clears transient interaction state. */
    virtual void onDetach() = 0;
};

VN_GRAPHICS_NS_END

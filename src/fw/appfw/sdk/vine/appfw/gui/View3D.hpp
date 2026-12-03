#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/raw_ptr.hpp>

VN_APPFWGUI_NS_BEGIN

class Viewer;

/**
 * @brief The 3D-picture ability of a view: the picture request it presents, plus the area's frame request.
 *
 * @details
 * - AN ABILITY, NOT A VIEW KIND: a view whose presentation is a render area derives this interface beside its own
 *   base (a `DocumentView` that draws 3D derives `DocumentView` and `View3D`); a consumer asks for it with
 *   `dynamic_cast<gui::View3D*>(gui::targetView(target))`, and a failed cast IS the answer "this view has no 3D
 *   area". The framework keeps no taxonomy of view kinds and no registry of abilities - see
 *   `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`.
 * - THE CAST IS THE ONLY QUESTION: an implementation never returns null. A view that has no area does not derive
 *   the interface, so "implements it" and "has an area" cannot disagree.
 * - WHAT IT ANSWERS IS THE PICTURE, NOT THE WIDGET (`G14`): `viewer()` is the request object (what the chain is made
 *   of and what the picture means), and `requestFrame()` asks the presenting area for one frame. A command therefore
 *   never names a control: the same ability can be answered by a headless host whose picture is drawn off screen.
 * - WHICH AREA: a view that hosts several panes answers for the one the user last worked in - the view owns that
 *   decision because the view created the panes; the framework keeps no pane registry and no layout rule.
 * - NOT GATED ON ACTIVATION: this is a query, so an off-screen view returns the same request before and after
 *   `activate()`. WHO may ask is the caller's decision - `gui::resolveCommandTarget()` asks only the host's current
 *   view.
 * - NO LOOK VOCABULARY OF ITS OWN: the request's verbs (`viewerOptions()`, `setRecipe()`, `setStyle()`) live on
 *   `Viewer`; a second spelling here would let two implementations disagree about one request (`G1`).
 */
class VN_APPFW_API View3D {
  public:
    View3D()          = default;
    virtual ~View3D();

  public:
    /**
     * @brief Returns the picture this view presents: the request object of its render area.
     *
     * @return The viewer, borrowed; its lifetime is the view's (the view owns the area and the area owns the viewer).
     *         Never null - an implementation that had nothing to return would not derive this interface.
     */
    [[nodiscard]] virtual raw_ptr<Viewer> viewer() const = 0;

    /**
     * @brief Asks the presenting area to draw one frame.
     *
     * @details
     * - A REQUEST, not an immediate draw: the frame lands on the area's next drawing beat and several requests in one
     *   beat merge. A change that only edits the request produces no frame by itself, which is why a caller that
     *   changed the picture asks for one.
     * - A no-op while the area is off screen: the request is not queued for later, the next attach draws the current
     *   request anyway.
     */
    virtual void requestFrame() = 0;
};

VN_APPFWGUI_NS_END

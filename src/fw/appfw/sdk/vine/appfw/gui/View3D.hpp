#pragma once

#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

class RenderControl;

/**
 * @brief The 3D-area ability of a view: the interface a command names when it must act on a render area.
 *
 * @details
 * - AN ABILITY, NOT A VIEW KIND: a view whose presentation is a render area derives this interface beside its own
 *   base (a `DocumentView` that draws 3D derives `DocumentView` and `View3D`); a consumer asks for it with
 *   `dynamic_cast<gui::View3D*>(gui::targetView(target))`, and a failed cast IS the answer "this view has no 3D
 *   area". The framework keeps no taxonomy of view kinds and no registry of abilities - see
 *   `../decisions/ADR-2026-11-29-view-abilities-are-interfaces.md`.
 * - THE CAST IS THE ONLY QUESTION: an implementation never returns null. A view that has no area does not derive
 *   the interface, so "implements it" and "has an area" cannot disagree.
 * - WHICH AREA: a view that hosts several panes answers for the one the user last worked in - the view owns that
 *   decision because the view created the panes; the framework keeps no pane registry and no layout rule.
 * - NOT GATED ON ACTIVATION: this is a query, so an off-screen view returns the same control before and after
 *   `activate()`. WHO may ask is the caller's decision - `gui::resolveCommandTarget()` asks only the host's current
 *   view.
 * - WHAT THE AREA OWNS: the render-effect request (`RenderControl::viewerOptions()` / `setRecipe()` / `setStyle()` /
 *   `setShadingMode()` / `requestFrame()`). This interface hands out the area and deliberately carries no look
 *   vocabulary of its own: a second spelling of `setShadingMode()` here would let two implementations disagree about
 *   one request.
 */
class VN_APPFW_API View3D {
  public:
    View3D()          = default;
    virtual ~View3D();

  public:
    /**
     * @brief Returns the render area this view presents its document through.
     *
     * @return The view's control, borrowed; its lifetime is the view's (the view owns the control and destroys it with
     *         itself). Never null - an implementation that had nothing to return would not derive this interface.
     */
    virtual RenderControl* renderControl() const = 0;
};

VN_APPFWGUI_NS_END

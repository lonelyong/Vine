#include <vine/graphics/InputRouter.hpp>

#include <cmath>
#include <cstddef>

#include <vine/graphics/CameraManipulator.hpp>
#include <vine/graphics/ViewInputRegion.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/KeyCode.hpp>

VN_GRAPHICS_NS_BEGIN

InputRouter::ButtonOwner InputRouter::owner(vn::windowing::MouseButton button) const noexcept
{
    return buttons_[static_cast<std::size_t>(button)];
}

void InputRouter::setOwner(vn::windowing::MouseButton button, ButtonOwner owner) noexcept
{
    buttons_[static_cast<std::size_t>(button)] = owner;
}

vn::windowing::MouseButton InputRouter::gestureButton() const noexcept
{
    for (std::size_t index = 1; index < buttons_.size(); ++index) {
        const ButtonOwner held_by = buttons_[index];
        if (held_by == ButtonOwner::GesturePending || held_by == ButtonOwner::GestureCaptured) {
            return static_cast<vn::windowing::MouseButton>(index);
        }
    }
    return vn::windowing::MouseButton::None;
}

bool InputRouter::anyButtonDown() const noexcept
{
    for (std::size_t index = 1; index < buttons_.size(); ++index) {
        if (buttons_[index] != ButtonOwner::Up) {
            return true;
        }
    }
    return false;
}

void InputRouter::clearGesture() noexcept
{
    gesture_kind_    = GestureKind::None;
    gesture_region_ = nullptr;
}

void InputRouter::cancelGestureHandler(Tool::CancelReason reason)
{
    switch (gesture_kind_) {
    case GestureKind::Tool:
        if (tool_ != nullptr) {
            tool_->onCancel(reason); // the one terminal call: nothing was committed
        }
        break;
    case GestureKind::Region:
        if (gesture_region_ != nullptr) {
            gesture_region_->onCancel(reason);
        }
        break;
    case GestureKind::None: break;
    }
}

void InputRouter::endGesture(Tool::CancelReason reason)
{
    const vn::windowing::MouseButton button = gestureButton();
    if (button == vn::windowing::MouseButton::None) {
        clearGesture();
        return;
    }
    // The button stays DOWN and owned by nobody: the pointer is still held, so its motion is not a hover, and its
    // release belongs to no one - the same state a press nobody accepted is in.
    setOwner(button, ButtonOwner::Nobody);
    cancelGestureHandler(reason);
    clearGesture();
}

void InputRouter::endToolGesture(Tool::CancelReason reason)
{
    if (gesture_kind_ == GestureKind::Tool) {
        endGesture(reason);
    }
}

bool InputRouter::activateTool(rptr<Tool> tool, rptr<ToolContext> context)
{
    if (tool == nullptr) {
        deactivateTool(); // "no tool" is one request, however a host spells it
        return false;
    }
    if (context == nullptr) {
        // A tool that could answer nothing is not an activation (`N7`); the answer says the router did not take it.
        return false;
    }
    if (tool_ == tool && context_ == context) {
        return true; // already this activation: reporting a deactivation and an activation would be two answers
    }

    // ONE ACTIVATION AT A TIME (`C1` `C5`): end the gesture on the old tool, deactivate it, and only then activate
    // the new one - no moment exists in which two tools believe they are active. A region gesture is not the old
    // tool's gesture and is left alone (the region is not part of tool activation).
    endToolGesture(Tool::CancelReason::Replaced);
    if (tool_ != nullptr) {
        tool_->onDeactivate();
    }

    tool_    = tool;
    context_ = context;
    tool_->onActivate(*context_);
    return true;
}

void InputRouter::deactivateTool()
{
    if (tool_ == nullptr) {
        return;
    }
    // A gesture that was running ends first, because the tool is about to forget everything it was holding.
    endToolGesture(Tool::CancelReason::Deactivated);
    tool_->onDeactivate();
    tool_    = nullptr;
    context_ = nullptr;
}

void InputRouter::endNavigationDrags()
{
    for (std::size_t index = 1; index < buttons_.size(); ++index) {
        if (buttons_[index] != ButtonOwner::Navigation) {
            continue;
        }
        buttons_[index] = ButtonOwner::Up;
        if (manipulator_ == nullptr) {
            continue;
        }
        // The release it will never receive, at the last known position.
        vn::windowing::MouseEvent release;
        release.button  = static_cast<vn::windowing::MouseButton>(index);
        release.x       = last_x_;
        release.y       = last_y_;
        release.pressed = false;
        manipulator_->onMouseRelease(release);
    }
}

void InputRouter::cancelGesture(Tool::CancelReason reason)
{
    // A cancel says the host no longer knows what the pointer is doing: end BOTH kinds of drag. Ending only the
    // tool/region gesture would leave a navigation drag steering the camera with no release ever coming.
    endGesture(reason);
    endNavigationDrags();
    if (hovered_region_ != nullptr) {
        hovered_region_->onHoverLeave();
        hovered_region_ = nullptr;
    }
    // A press nobody owned is over too: nothing is down as far as this router knows, so hover works again.
    buttons_.fill(ButtonOwner::Up);
}

void InputRouter::withdrawRegion(rptr<ViewInputRegion> region, Tool::CancelReason reason)
{
    if (region == nullptr) {
        return;
    }
    if (gesture_kind_ == GestureKind::Region && gesture_region_ == region) {
        endGesture(reason);
    }
    if (hovered_region_ == region) {
        hovered_region_->onHoverLeave();
        hovered_region_ = nullptr;
    }
}

bool InputRouter::beyondSlop(double x, double y) const noexcept
{
    return std::abs(x - press_.x) + std::abs(y - press_.y) > kClickSlopPixels;
}

void InputRouter::pushEvent(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region)
{
    last_x_ = event.x;
    last_y_ = event.y;

    if (event.button == vn::windowing::MouseButton::None) {
        onMove(event, region); // no button: an armed click's travel, a captured gesture's motion, or hover
        return;
    }
    if (event.pressed) {
        onPress(event, region);
        return;
    }
    onRelease(event);
}

void InputRouter::onMove(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region)
{
    // MOTION IS ROUTED PER OWNER, NOT ONE GESTURE AT A TIME: a tool/region gesture on one button and a navigation
    // drag on another can be in flight together, so a captured handler sees every move AND navigation sees its own
    // drag's moves.
    const vn::windowing::MouseButton gesture_button = gestureButton();
    if (gesture_button != vn::windowing::MouseButton::None) {
        const ButtonOwner held_by = owner(gesture_button);
        if (held_by == ButtonOwner::GesturePending) {
            // The armed click sees no motion: it does not own the drag until the router says so, and a handler that
            // has committed nothing must not be able to paint one.
            if (beyondSlop(event.x, event.y)) {
                abandonPending(event);
                return;
            }
        }
        else if (held_by == ButtonOwner::GestureCaptured) {
            switch (gesture_kind_) {
            case GestureKind::Tool:
                if (tool_ != nullptr) {
                    tool_->onMove(event);
                }
                break;
            case GestureKind::Region:
                if (gesture_region_ != nullptr) {
                    gesture_region_->onMove(event);
                }
                break;
            case GestureKind::None: break;
            }
        }
    }

    bool navigation_drag = false;
    for (std::size_t index = 1; index < buttons_.size(); ++index) {
        if (buttons_[index] == ButtonOwner::Navigation) {
            navigation_drag = true;
            break;
        }
    }
    if (navigation_drag) {
        // A HELD BUTTON IS A DRAG SOMEBODY OWNS, not hover: only the manipulator's own drag receives the motion,
        // and a press nobody accepted does not make the tool and manipulator both steer.
        if (manipulator_ != nullptr) {
            manipulator_->onMouseMove(event);
        }
        return;
    }

    // NO BUTTON DOWN: hover goes to the view region inside its own area first, then the tool (a handle-shaped tool
    // must know what the cursor is over before any press), then navigation. A held button owned by nobody is a drag
    // nobody steers and is never hover.
    if (anyButtonDown()) {
        return;
    }

    if (hovered_region_ != nullptr) {
        const bool still_over = region != nullptr && region == hovered_region_ && region->contains(event.x, event.y);
        if (!still_over) {
            hovered_region_->onHoverLeave();
            hovered_region_ = nullptr;
        }
    }
    if (region != nullptr && region->contains(event.x, event.y)) {
        hovered_region_ = region;
        region->onMove(event);
        return; // pointer is over view region: the scene tool does not receive this hover
    }

    if (tool_ != nullptr) {
        tool_->onMove(event);
    }
    if (manipulator_ != nullptr) {
        manipulator_->onMouseMove(event);
    }
}

void InputRouter::onPress(const vn::windowing::MouseEvent& event, rptr<ViewInputRegion> region)
{
    // ONE GESTURE AT A TIME (tool or view region): a press of another button while one is in flight is not offered
    // to the region, the tool or navigation. The button is still DOWN, so its motion is not hover.
    if (gestureButton() != vn::windowing::MouseButton::None) {
        setOwner(event.button, ButtonOwner::Nobody);
        return;
    }
    if (hovered_region_ != nullptr) {
        // A button going down ends hover, whoever ends up owning the press; the next uncaptured move re-enters it.
        hovered_region_->onHoverLeave();
        hovered_region_ = nullptr;
    }

    if (region != nullptr && region->contains(event.x, event.y)) {
        switch (region->onPress(event)) {
        case Tool::Claim::OnPress:
            gesture_kind_   = GestureKind::Region;
            gesture_region_ = region;
            setOwner(event.button, ButtonOwner::GestureCaptured);
            press_ = event;
            return;
        case Tool::Claim::OnRelease:
            gesture_kind_   = GestureKind::Region;
            gesture_region_ = region;
            setOwner(event.button, ButtonOwner::GesturePending);
            press_ = event;
            return;
        case Tool::Claim::None: break;
        }
    }

    if (tool_ != nullptr && context_ != nullptr) {
        switch (tool_->onPress(event)) {
        case Tool::Claim::OnPress:
            gesture_kind_   = GestureKind::Tool;
            gesture_region_ = nullptr;
            setOwner(event.button, ButtonOwner::GestureCaptured);
            press_ = event;
            return;
        case Tool::Claim::OnRelease:
            gesture_kind_   = GestureKind::Tool;
            gesture_region_ = nullptr;
            setOwner(event.button, ButtonOwner::GesturePending);
            press_ = event;
            return;
        case Tool::Claim::None: break;
        }
    }

    if (manipulator_ != nullptr) {
        setOwner(event.button, ButtonOwner::Navigation); // told about the press, so it gets the release back
        manipulator_->onMousePress(event);
        return;
    }
    // Down, and nobody's: still a drag, so a tool that paints on hover does not paint under a held button (`C10`).
    setOwner(event.button, ButtonOwner::Nobody);
}

void InputRouter::onRelease(const vn::windowing::MouseEvent& event)
{
    const ButtonOwner held_by = owner(event.button);
    setOwner(event.button, ButtonOwner::Up);

    // THE RELEASE GOES TO WHOEVER WAS TOLD ABOUT THE PRESS (`G4`), whatever other button is in flight: a navigation
    // drag ends when its own button is let go even if a gesture is armed or captured meanwhile.
    switch (held_by) {
    case ButtonOwner::GestureCaptured:
        switch (gesture_kind_) {
        case GestureKind::Tool:
            if (tool_ != nullptr) {
                tool_->onRelease(event); // the commit, and the only terminal of this gesture
            }
            break;
        case GestureKind::Region:
            if (gesture_region_ != nullptr) {
                gesture_region_->onRelease(event);
            }
            break;
        case GestureKind::None: break;
        }
        clearGesture();
        return;
    case ButtonOwner::GesturePending:
        if (beyondSlop(event.x, event.y)) {
            // A drag nobody sent a move for: it is navigation's, stated the way the user made it. The armed gesture
            // ends once with its one terminal call before navigation takes over (a gesture never ends twice or not
            // at all).
            cancelGestureHandler(Tool::CancelReason::Abandoned);
            clearGesture();
            if (manipulator_ != nullptr) {
                manipulator_->onMousePress(press_);
                manipulator_->onMouseRelease(event);
            }
            return;
        }
        switch (gesture_kind_) {
        case GestureKind::Tool:
            if (tool_ != nullptr) {
                tool_->onRelease(event); // the click the gesture armed
            }
            break;
        case GestureKind::Region:
            if (gesture_region_ != nullptr) {
                gesture_region_->onRelease(event);
            }
            break;
        case GestureKind::None: break;
        }
        clearGesture();
        return;
    case ButtonOwner::Navigation:
        if (manipulator_ != nullptr) {
            manipulator_->onMouseRelease(event);
        }
        return;
    case ButtonOwner::Nobody:
    case ButtonOwner::Up:
        return; // the press was never delivered, so its release is dropped
    }
}

void InputRouter::abandonPending(const vn::windowing::MouseEvent& event)
{
    const vn::windowing::MouseButton button = gestureButton();
    if (button == vn::windowing::MouseButton::None) {
        return;
    }
    cancelGestureHandler(Tool::CancelReason::Abandoned); // the click produced nothing
    clearGesture();

    if (manipulator_ == nullptr) {
        setOwner(button, ButtonOwner::Nobody); // still down, still nobody's
        return;
    }
    // REPLAYED FROM THE PRESS PIXEL: OrbitCameraManipulator reads absolute positions, so press-then-move is exactly
    // the drag the user made - no synthetic delta is invented.
    setOwner(button, ButtonOwner::Navigation);
    manipulator_->onMousePress(press_);
    manipulator_->onMouseMove(event);
}

void InputRouter::pushEvent(const vn::windowing::ScrollEvent& event)
{
    const vn::windowing::MouseButton button = gestureButton();
    if (button != vn::windowing::MouseButton::None) {
        if (gesture_kind_ == GestureKind::Tool && owner(button) == ButtonOwner::GestureCaptured && tool_ != nullptr) {
            tool_->onScroll(event); // the gesture has one owner, so no zoom mid-gesture
        }
        return; // an armed click or region gesture owns the gesture too: the wheel neither zooms nor reaches a tool
    }
    if (manipulator_ != nullptr) {
        manipulator_->onScroll(event);
    }
}

void InputRouter::pushEvent(const vn::windowing::KeyEvent& event)
{
    if (tool_ != nullptr && tool_->onKey(event)) {
        return; // the tool consumed it
    }

    // ESCAPE IS THE ROUTER'S: it terminates the gesture this type is holding. A tool that wanted it said so above.
    if (event.pressed && event.code == vn::windowing::KeyCode::Escape && gestureButton() != vn::windowing::MouseButton::None) {
        cancelGesture(Tool::CancelReason::Escape);
        return;
    }

    if (manipulator_ == nullptr) {
        return;
    }
    if (event.pressed) {
        manipulator_->onKeyDown(event);
    }
    else {
        manipulator_->onKeyUp(event);
    }
}

VN_GRAPHICS_NS_END

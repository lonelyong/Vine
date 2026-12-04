#include <vine/graphics/InputRouter.hpp>

#include <cmath>
#include <cstdint>

#include <vine/graphics/CameraManipulator.hpp>
#include <vine/windowing/InputEvent.hpp>
#include <vine/windowing/KeyCode.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{
/// The bit a button owns: None (0) owns none, Left owns the first bit - the same rule the Qt host applies.
std::uint32_t bitFor(vn::windowing::MouseButton button) noexcept
{
    const auto index = static_cast<std::uint32_t>(button);
    return index == 0u ? 0u : 1u << (index - 1u);
}

/// The buttons this router can be told about, by value (MouseButton::None .. MouseButton::XButton2).
constexpr std::uint32_t kMouseButtonCount = 6u;
} // namespace

void InputRouter::activateTool(raw_ptr<Tool> tool, raw_ptr<ToolContext> context)
{
    if (tool == nullptr) {
        deactivateTool(); // "no tool" is one request, however a host spells it
        return;
    }
    if (context == nullptr) {
        return; // a tool that could answer nothing is not an activation (`N7`)
    }
    if (tool_ == tool && context_ == context) {
        return; // already this activation: reporting a deactivation and an activation would be two answers
    }

    // ONE ACTIVATION AT A TIME (`C1` `C5`): end the gesture on the old tool, deactivate it, and only then activate
    // the new one - no moment exists in which two tools believe they are active.
    endToolGesture(Tool::CancelReason::Replaced);
    if (tool_ != nullptr) {
        tool_->onDeactivate();
    }

    tool_    = tool;
    context_ = context;
    if (tool_ != nullptr) {
        tool_->onActivate(*context_);
    }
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

void InputRouter::endToolGesture(Tool::CancelReason reason)
{
    if (gesture_ == Gesture::None) {
        return;
    }
    gesture_        = Gesture::None;
    gesture_button_ = vn::windowing::MouseButton::None;
    if (tool_ != nullptr) {
        tool_->onCancel(reason); // the one terminal call: nothing was committed
    }
}

void InputRouter::cancelGesture(Tool::CancelReason reason)
{
    // A cancel says the host no longer knows what the pointer is doing, so hover is not left switched off waiting for
    // a release that may never come.
    buttons_down_ = 0u;

    if (gesture_ != Gesture::None) {
        endToolGesture(reason);
        return;
    }

    // No tool gesture: a surface that lost the pointer still has to end navigation's drag, or the manipulator keeps
    // steering on later hover moves (the release it expects will never arrive).
    if (navigating_buttons_ == 0u || manipulator_ == nullptr) {
        return;
    }
    for (std::uint32_t index = 1u; index < kMouseButtonCount; ++index) {
        const auto button = static_cast<vn::windowing::MouseButton>(index);
        if ((navigating_buttons_ & bitFor(button)) == 0u) {
            continue;
        }
        vn::windowing::MouseEvent release;
        release.button  = button;
        release.x       = last_x_;
        release.y       = last_y_;
        release.pressed = false;
        manipulator_->onMouseRelease(release);
    }
    navigating_buttons_ = 0u;
}

bool InputRouter::beyondSlop(double x, double y) const noexcept
{
    return std::abs(x - press_.x) + std::abs(y - press_.y) > kClickSlopPixels;
}

void InputRouter::pushEvent(const vn::windowing::MouseEvent& event)
{
    last_x_ = event.x;
    last_y_ = event.y;

    if (event.button == vn::windowing::MouseButton::None) {
        // A move: the captured gesture's motion, an armed press's travel, or hover.
        switch (gesture_) {
        case Gesture::Captured:
            if (tool_ != nullptr) {
                tool_->onMove(event);
            }
            return;
        case Gesture::Pending:
            // The armed click sees no motion: it does not own the drag until the router says so, and a tool that has
            // committed nothing must not be able to paint one.
            if (beyondSlop(event.x, event.y)) {
                abandonPending(event);
            }
            return;
        case Gesture::None: break;
        }

        // HOVER: the tool first (a handle-shaped tool must know what the cursor is over before any press), then
        // navigation. A button down is a drag somebody owns - even when that is nobody - so it is not a hover.
        if (buttons_down_ == 0u && tool_ != nullptr) {
            tool_->onMove(event);
        }
        if (manipulator_ != nullptr) {
            manipulator_->onMouseMove(event);
        }
        return;
    }

    if (event.pressed) {
        onPress(event);
    }
    else {
        onRelease(event);
    }
}

void InputRouter::onPress(const vn::windowing::MouseEvent& event)
{
    // The pointer now holds a button, whoever ends up owning the press: that is what turns a later move from hover
    // into motion (`C10`).
    buttons_down_ |= bitFor(event.button);

    // ONE GESTURE, ONE OWNER: a press of another button while a gesture is in flight is ignored until that one ends.
    if (gesture_ != Gesture::None) {
        return;
    }

    if (tool_ != nullptr && context_ != nullptr) {
        switch (tool_->onPress(event)) {
        case Tool::Claim::OnPress:
            gesture_        = Gesture::Captured;
            gesture_button_ = event.button;
            press_          = event;
            return;
        case Tool::Claim::OnRelease:
            gesture_        = Gesture::Pending;
            gesture_button_ = event.button;
            press_          = event;
            return;
        case Tool::Claim::None: break;
        }
    }

    if (manipulator_ != nullptr) {
        navigating_buttons_ |= bitFor(event.button);
        manipulator_->onMousePress(event);
    }
}

void InputRouter::onRelease(const vn::windowing::MouseEvent& event)
{
    // The pointer let the button go, whichever handler was told about the press - so hover becomes possible again.
    buttons_down_ &= ~bitFor(event.button);

    if (gesture_ == Gesture::Captured) {
        if (event.button != gesture_button_) {
            return; // another button's release cannot end the captured gesture
        }
        gesture_        = Gesture::None;
        gesture_button_ = vn::windowing::MouseButton::None;
        if (tool_ != nullptr) {
            tool_->onRelease(event); // the commit, and the only terminal of this gesture
        }
        return;
    }

    if (gesture_ == Gesture::Pending) {
        if (event.button != gesture_button_) {
            return;
        }
        const bool travelled = beyondSlop(event.x, event.y);
        gesture_             = Gesture::None;
        gesture_button_      = vn::windowing::MouseButton::None;
        if (travelled) {
            // A drag nobody sent a move for: it is navigation's, stated the way the user made it.
            if (manipulator_ != nullptr) {
                manipulator_->onMousePress(press_);
                manipulator_->onMouseRelease(event);
            }
            return;
        }
        if (tool_ != nullptr) {
            tool_->onRelease(event);
        }
        return;
    }

    // Navigation's own release, and only for a button it was told about - a release whose press a tool claimed is
    // the tail of a gesture navigation never had.
    if ((navigating_buttons_ & bitFor(event.button)) != 0u) {
        navigating_buttons_ &= ~bitFor(event.button);
        if (manipulator_ != nullptr) {
            manipulator_->onMouseRelease(event);
        }
    }
}

void InputRouter::abandonPending(const vn::windowing::MouseEvent& event)
{
    gesture_        = Gesture::None;
    gesture_button_ = vn::windowing::MouseButton::None;
    if (tool_ != nullptr) {
        tool_->onCancel(Tool::CancelReason::Abandoned); // the click produced nothing
    }

    if (manipulator_ == nullptr) {
        return;
    }
    // REPLAYED FROM THE PRESS PIXEL: OrbitCameraManipulator reads absolute positions, so press-then-move is exactly
    // the drag the user made - no synthetic delta is invented.
    navigating_buttons_ |= bitFor(press_.button);
    manipulator_->onMousePress(press_);
    manipulator_->onMouseMove(event);
}

void InputRouter::pushEvent(const vn::windowing::ScrollEvent& event)
{
    if (gesture_ == Gesture::Captured) {
        if (tool_ != nullptr) {
            tool_->onScroll(event); // the gesture has one owner, so no zoom mid-gesture
        }
        return;
    }
    if (gesture_ == Gesture::Pending) {
        return; // an armed click owns the gesture until it ends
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
    if (event.pressed && event.code == vn::windowing::KeyCode::Escape && gesture_ != Gesture::None) {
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

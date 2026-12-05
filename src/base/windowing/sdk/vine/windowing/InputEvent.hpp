#pragma once

#include "windowing_global.hpp"

#include "KeyCode.hpp"
#include "MouseButton.hpp"

VN_WINDOWING_NS_BEGIN

/**
 * @brief Keyboard key event.
 *
 * Published on key press and release. A repeat is a key press generated while
 * the key is held down.
 */
struct KeyEvent {
    KeyCode     code      = KeyCode::Unknown; // Physical key that changed.
    ModifierKey modifiers = ModifierKey::None;
    bool        pressed   = false; // false when the key was released.
    bool        repeat    = false; // true for auto-repeat presses.
};

/**
 * @brief Mouse button / motion event.
 *
 * x/y are the pointer position in the SURFACE's logical coordinates (origin at the top-left); dx/dy are the deltas
 * since the previous event in the same space. A host whose platform reports device pixels converts them once, where
 * it builds the value: this vocabulary states one space, and it is the logical one (see ResizeEvent for the
 * deliberate exception, a size that a swapchain is built from).
 * When only the pointer moved (no button involved) button is MouseButton::None.
 */
struct MouseEvent {
    MouseButton button    = MouseButton::None;
    ModifierKey modifiers = ModifierKey::None;
    double      x         = 0.0;
    double      y         = 0.0;
    double      dx        = 0.0;
    double      dy        = 0.0;
    bool        pressed   = false; // true for a button press, false for a release.
};

/**
 * @brief Mouse wheel / scroll event.
 *
 * deltaX/deltaY are scroll amounts; a positive deltaY scrolls up/away, a
 * positive deltaX scrolls right. Units are lines (or notches) by default.
 */
struct ScrollEvent {
    double      deltaX    = 0.0;
    double      deltaY    = 0.0;
    ModifierKey modifiers = ModifierKey::None;
    /// Cursor position the wheel turned at, in the same surface logical coordinates MouseEvent::x/y uses.
    /// A surface shared by several views routes by it; a single-view host ignores it.
    double x              = 0.0;
    double y              = 0.0;
};

/**
 * @brief Window surface resize event.
 *
 * Carries the new client-area size in DEVICE pixels - the deliberate exception to the pointer events' logical
 * space: this is the extent a render backend rebuilds its swapchain to, and a swapchain is measured in pixels.
 */
struct ResizeEvent {
    int width  = 0; // New client width in pixels.
    int height = 0; // New client height in pixels.
};

VN_WINDOWING_NS_END

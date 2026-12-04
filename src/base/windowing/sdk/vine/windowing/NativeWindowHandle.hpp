#pragma once

#include "windowing_global.hpp"

#include <cstdint>

VN_WINDOWING_NS_BEGIN

/**
 * @brief The platform API a native window handle belongs to.
 *
 * @details
 * - A handle is meaningful only to the library that produced it: an Xlib window and an xcb window are both XIDs, yet a
 *   surface created for one of them on the other's connection is the pairing this enum exists to refuse
 *   (`windowing-design.md` 2.7).
 * - `None` is a handle that names nothing: a window that has not been created, or one already destroyed.
 */
enum class NativeApi : std::uint8_t
{
    None = 0,
    Xcb,
    Xlib,
    Win32,
    Cocoa,
};

/**
 * @brief A native window handle together with the API that may interpret it.
 *
 * @details
 * - The value is a `void*` because the handle crosses layers that hold no platform header: an `HWND`, an X11 `Window`
 *   (an XID widened to a pointer), or an `NSWindow*`.
 * - The pair travels BY VALUE. A consumer copies it; nothing in the tree stores a pointer into the window.
 *
 * @note A bare `void*` is not enough once two libraries can create windows: the surface is accepted and the first
 *       frames never present, which raises no error at the hand-off (`windowing-design.md` 6.4).
 */
struct NativeWindowHandle {
    void*     value{ nullptr };       ///< The platform handle; `nullptr` when there is none.
    NativeApi api{ NativeApi::None }; ///< The API that may interpret @ref value.

    /**
     * @brief Reports whether the handle names a window whose API is known.
     *
     * @return true when @ref value is set and @ref api is not `None`.
     */
    [[nodiscard]] bool isValid() const noexcept
    {
        return value != nullptr && api != NativeApi::None;
    }

    /**
     * @brief Compares both halves: two handles are equal when the same API produced the same window.
     *
     * @details
     * - The API is part of the value, so an Xlib window and an xcb window are never "the same window" by accident: a
     *   consumer that compares handles (a target deciding whether it already serves this window) compares the pair.
     *
     * @param lhs First handle.
     * @param rhs Second handle.
     * @return true when @ref value and @ref api both match.
     */
    friend bool operator==(const NativeWindowHandle& lhs, const NativeWindowHandle& rhs) noexcept = default;
};

VN_WINDOWING_NS_END

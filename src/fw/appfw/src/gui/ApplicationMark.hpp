#pragma once

#include <filesystem>

#include <QIcon>

#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>

VN_APPFWGUI_NS_BEGIN

namespace detail
{

/**
 * @brief Resolves the application mark path an identity surface draws under @p theme.
 *
 * @details
 * - Resolution order: `info.logo_dark` (dark theme only), `info.logo`, then the framework's built-in mark compiled
 *   into the framework library (`:/appfw/app-mark.svg` / `:/appfw/app-mark-dark.svg`). A path is accepted only when it
 *   can actually be read (an existing SVG that parses, or an existing raster the image reader accepts), so an
 *   unreadable dark variant falls back to the primary mark instead of silently leaving the surface blank.
 * - A declared path that cannot be read is logged once (not once per theme switch), so a wrong resource path is
 *   diagnosable without the application failing over decoration.
 * - The framework's mark lives in the framework library, not in a plugin: it is registered before any plugin loads, so
 *   a host that declares no mark has a window icon and splash logo from the first moment.
 *
 * @param info  Application identity holding the primary mark and its optional dark variant.
 * @param theme Effective application theme.
 * @return The readable mark path to draw, or an empty path when even the framework fallback is unavailable.
 */
std::filesystem::path resolveMarkPath(const AppInfo& info, Theme theme);

/**
 * @brief Loads one application mark path into a QIcon.
 *
 * @param path File path or Qt resource path; empty answers a null icon.
 * @return The icon, or a null icon when @p path is empty or unreadable.
 */
QIcon loadMark(const std::filesystem::path& path);

/**
 * @brief The application mark an in-app identity surface (ribbon title mark, about page, startup frame) draws.
 *
 * @param info  Application identity.
 * @param theme Effective application theme; selects `logo_dark` for dark surfaces.
 * @return The resolved icon, or a null icon when nothing resolves.
 */
QIcon themedMark(const AppInfo& info, Theme theme);

/**
 * @brief The theme-neutral application window/taskbar icon of @p info.
 *
 * @details
 * - Always resolves the primary mark (or the framework's primary mark), never the dark in-app variant: the window
 *   and taskbar icon is the same identity as the Windows executable icon on both light and dark taskbars.
 *
 * @param info Application identity.
 * @return The window icon, or a null icon when nothing resolves.
 */
QIcon windowMark(const AppInfo& info);

} // namespace detail

VN_APPFWGUI_NS_END

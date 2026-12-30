#pragma once

#include <QByteArray>
#include <QIcon>
#include <QString>

#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

namespace detail
{

/**
 * @brief Builds a vector-backed QIcon from SVG markup.
 *
 * @details
 * - The returned QIcon keeps the SVG source and rasterizes at every requested size and device pixel ratio with
 *   antialiasing, aspect-preserving fit and an optional transparent margin, so one icon stays sharp from a 16 px
 *   ribbon button to a 256 px window icon.
 * - @p margin is a fraction of the icon's square side, applied equally on every edge; it scales with the requested
 *   size instead of acting as a fixed pixel border.
 *
 * @param svg SVG document bytes.
 * @param margin Transparent inset per edge as a fraction of the icon square, in [0, 0.5); 0 means full bleed.
 * @param name Optional source name that QIcon::name() reports.
 * @return The icon, or a null icon when @p svg is empty or invalid, or @p margin is out of range.
 */
QIcon makeSvgIcon(const QByteArray& svg, double margin = 0.0, const QString& name = QString());

/**
 * @brief Reads an SVG file or Qt resource into a vector-backed QIcon.
 *
 * @param path File or Qt resource path.
 * @param margin Transparent inset per edge as a fraction of the icon square, in [0, 0.5).
 * @return The icon, or a null icon when @p path cannot be read, is not valid SVG, or @p margin is out of range.
 */
QIcon loadSvgIcon(const QString& path, double margin = 0.0);

/**
 * @brief Loads an icon file or Qt resource path, choosing the vector SVG engine for `.svg` paths.
 *
 * @details
 * - A path ending in `.svg` (case-insensitive) is read through loadSvgIcon(); every other path is loaded by QIcon()
 *   unchanged. This is the one path-to-icon rule shared by Icon's constructor and the application-mark loader.
 *
 * @param path File or Qt resource path; empty answers a null icon.
 * @return The icon, or a null icon when @p path is empty or cannot be loaded.
 */
QIcon loadIconFromPath(const QString& path);

} // namespace detail

VN_APPFWGUI_NS_END

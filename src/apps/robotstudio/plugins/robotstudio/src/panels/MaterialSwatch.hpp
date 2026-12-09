#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QString>

#include <vine/Color.hpp>
#include <vine/Colorf.hpp>

namespace robotstudio
{

/**
 * @brief Converts a model colour (linear) to the 8-bit sRGB value a swatch and a field show.
 *
 * @param color The material's model colour.
 * @return The screen colour a `QColor` widget paints.
 */
inline QColor screenColor(const vn::Colorf& color)
{
    const vn::Color encoded = color.toColor();
    return QColor(encoded.r, encoded.g, encoded.b, encoded.a);
}

/**
 * @brief A small colour swatch; the outline keeps white visible on a white surface.
 *
 * @param color The screen colour to fill the swatch with.
 * @return A 12-pixel icon carrying that colour.
 */
inline QIcon swatchIcon(const QColor& color)
{
    QPixmap pixmap(12, 12);
    pixmap.fill(color);
    QPainter painter(&pixmap);
    painter.setPen(QColor(60, 60, 60));
    painter.drawRect(0, 0, pixmap.width() - 1, pixmap.height() - 1);
    painter.end();
    return QIcon(pixmap);
}

/**
 * @brief The swatch's tooltip: the channels in the panel's own 0..255 spelling.
 *
 * @param color The screen colour the swatch shows.
 * @return The channel text.
 */
inline QString colorText(const QColor& color)
{
    return QStringLiteral("R %1, G %2, B %3, A %4").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

} // namespace robotstudio

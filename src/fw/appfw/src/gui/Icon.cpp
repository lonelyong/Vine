#include <vine/appfw/gui/Icon.hpp>

#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QRectF>
#include <QSvgRenderer>

#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

struct Icon::Impl {
    QIcon qicon;
};

Icon::Icon()
  : d(new Impl())
{}

Icon::Icon(const QIcon& qicon)
  : d(new Impl())
{
    d->qicon = qicon;
}

Icon::Icon(const String& path)
  : d(new Impl())
{
    d->qicon = QIcon(vn::appfw::detail::toQString(path));
}

Icon Icon::fromSvg(const String& svg)
{
    if (svg.empty()) {
        return Icon();
    }

    // One rendered size for every inline-SVG icon: QIcon scales the pixmap to the button or list row that shows it.
    constexpr int kSvgIconSize = 64;
    QSvgRenderer  renderer(vn::appfw::detail::toQByteArray(svg));
    if (!renderer.isValid()) {
        return Icon();
    }

    QImage image(kSvgIconSize, kSvgIconSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        renderer.render(&painter, QRectF(0, 0, kSvgIconSize, kSvgIconSize));
    }
    return Icon(QIcon(QPixmap::fromImage(image)));
}

Icon::Icon(const Icon& other)
  : d(new Impl())
{
    d->qicon = other.d->qicon;
}

Icon& Icon::operator=(const Icon& other)
{
    if (this != &other) {
        d->qicon = other.d->qicon;
    }

    return *this;
}

Icon::~Icon() = default;

const QIcon& Icon::value() const
{
    return d->qicon;
}

bool Icon::isNull() const
{
    return d ? d->qicon.isNull() : true;
}

Icon::operator QIcon() const
{
    return d->qicon;
}

VN_APPFWGUI_NS_END

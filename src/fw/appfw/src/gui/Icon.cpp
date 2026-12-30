#include <vine/appfw/gui/Icon.hpp>

#include <QIcon>

#include "SvgIconEngine.hpp"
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
    d->qicon = detail::loadIconFromPath(vn::appfw::detail::toQString(path));
}

Icon Icon::fromSvg(const String& svg)
{
    return fromSvg(svg, IconOptions{});
}

Icon Icon::fromSvg(const String& svg, const IconOptions& options)
{
    return Icon(detail::makeSvgIcon(vn::appfw::detail::toQByteArray(svg), options.margin));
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

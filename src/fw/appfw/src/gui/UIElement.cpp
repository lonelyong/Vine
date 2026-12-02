#include <vine/appfw/gui/UIElement.hpp>

#include <QAction>

#include <vine/appfw/gui/UIElementData.hpp>


VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(UIElement, Object)

namespace
{} // namespace

UIElement::UIElement(UIElementData* data, QObject* impl)
  : d(data)
{
    attachImpl(impl);
}

UIElement::UIElement(UIObject* impl)
  : d(new UIElementData())
{
    attachImpl(impl);
}

void UIElement::attachImpl(UIObject* impl, bool owns_impl)
{
    if (d->impl_destroyed_connection) {
        QObject::disconnect(d->impl_destroyed_connection);
        d->impl_destroyed_connection = QMetaObject::Connection{};
    }

    d->impl         = impl;
    d->impl_deleted = false;
    d->owns_impl    = owns_impl;

    // A null impl is valid for detached elements (e.g. DockPanel) whose native widget is attached later.
    if (impl == nullptr) {
        return;
    }

    d->impl_destroyed_connection = QObject::connect(impl, &QObject::destroyed, [this](QObject*) {
        d->impl         = nullptr; // prevent dtor from double-deleting
        d->impl_deleted = true;
        if (d->owns_impl) {
            delete this; // self-destruct when impl goes away
        }
    });
}

UIElement::~UIElement()
{
    if (d->impl) {
        QObject::disconnect(d->impl_destroyed_connection);
        if (d->owns_impl) {
            delete d->impl;
        }
    }
    delete d;
}

String UIElement::name() const
{
    return d->name;
}

void UIElement::setName(const String& name)
{
    d->name = name;
}

QObject* UIElement::impl() const
{
    return d->impl;
}

void UIElement::setOwnsImpl(bool owns)
{
    d->owns_impl = owns;
}

VN_APPFWGUI_NS_END

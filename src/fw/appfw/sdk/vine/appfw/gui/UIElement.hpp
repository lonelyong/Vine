#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/Events.hpp>
#include <vine/Object.hpp>
#include <vine/String.hpp>

class QObject;

VN_APPFWGUI_NS_BEGIN
using UIObject = QObject;

struct UIElementData;

class VN_APPFW_API UIElement : public Object {
    VN_OBJECT_META_DECL

  protected:
    UIElement(UIElementData* data, UIObject* impl);
    UIElement(UIObject* impl);

    /**
     * @brief Binds (or rebinds) the native object this wrapper speaks for, and installs the lifetime hook.
     *
     * @details
     * - The hook is what makes a detached wrapper safe: when the native object is destroyed, `impl()` turns null and,
     *   with `owns_impl`, the wrapper deletes itself. A wrapper built with a null impl - `DockPanel` before it is
     *   attached - has to come through here rather than assigning `impl` directly.
     * - Rebinding disconnects the previous hook first and resets `impl_deleted`.
     *
     * @param impl      Native object, or nullptr for a detached wrapper.
     * @param owns_impl Whether the wrapper deletes the native object at destruction.
     */
    void attachImpl(UIObject* impl, bool owns_impl = true);

  public:
    virtual ~UIElement();

  public:
    String       name() const;
    virtual void setName(const String& name);


    virtual UIObject* impl() const;

    template <typename TImpl>
    TImpl* impl() const
    {
        return (TImpl*)impl();
    }

    void setOwnsImpl(bool owns);

  public:
    const Event<UIElement, PropertyChangedEventArgs<String>> name_changed;

  protected:
    UIElementData* const d;
};

VN_APPFWGUI_NS_END

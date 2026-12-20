#pragma once

#include "Gui.hpp"
#include "UIElement.hpp"

class QWidget;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Generic control container: wraps any native QWidget so it fits into
 * the framework's UIElement system.
 *
 * Used to attach third-party/custom controls (QComboBox, QLineEdit,
 * self-drawn controls, etc.) to ribbon groups, dock panels, or anywhere that
 * accepts a UIElement; it is also the common base class for control wrappers
 * such as RibbonButton/RibbonGroup/RibbonTab/RibbonBar/DockPanel/StatusBar,
 * uniformly providing QWidget-level common properties.
 *
 * @note This header only forward-declares QWidget and includes no Qt headers;
 * with owns=true (default) this container owns the native control. Once the
 * control is taken over by a host (e.g. SARibbonPanel), destroying the
 * control triggers this container's release automatically.
 */
class VN_APPFW_API Control : public UIElement {
    VN_OBJECT_META_DECL

  public:
    explicit Control(QWidget* native, bool owns = true);
    ~Control() override;

  public:
    /**
     * @brief Whether the control is enabled.
     */
    void setEnabled(bool on);

    /**
     * @brief Gets whether the control accepts interaction.
     *
     * @return true when the native control is enabled.
     */
    bool isEnabled() const;

    /**
     * @brief Shows or hides the control.
     *
     * @details
     * - While the wrapped widget has a parent, the request goes straight to Qt.
     * - A control with NO parent is being built (`appfw-ribbon.md` 2.11): the request is honoured without a window - the
     *   widget and its children report themselves visible, but `Qt::WA_DontShowOnScreen` keeps the window system from
     *   mapping it - and the request is applied as the ordinary child it becomes once a parent gives it a place.
     *
     * @note
     * - A top-level is a `Window`, whose `show()` opens the window. This method never maps a parentless control itself.
     *
     * @param on true to show the control, false to hide it.
     */
    void setVisible(bool on);

    /**
     * @brief Gets whether the control is shown.
     *
     * @return true when the native control is visible; a control being built answers for what it was asked, while the
     *         window system has not seen it yet.
     */
    bool isVisible() const;
    /**
     * @brief Tooltip text.
     */
    void   setTooltip(const String& t);
    String tooltip() const;
    /**
     * @brief Control width.
     */
    int width() const;
    /**
     * @brief Control height.
     */
    int height() const;
    /**
     * @brief Control size.
     */
    Size size() const;
    void setSize(const Size& s);

  protected:
    // Lets derived classes (RibbonButton, etc.) pass their own data block, deriving from ControlData
    // (see the private ControlData.hpp), so the data hierarchy mirrors the widget hierarchy.
    Control(UIElementData* data, QWidget* native, bool owns = true);
};

VN_APPFWGUI_NS_END

#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <QDockWidget>
#include <QPoint>
#include <QSize>
#include <QString>

#include <vine/String.hpp>

#include <vine/appfw/gui/Gui.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Converts between the framework's value types and the Qt types the widgets take.
 */
class Convert {
  public:
    /**
     * @brief Converts a Qt point to the framework's point.
     *
     * @param pt Qt point, in the same units.
     * @return The same coordinates as a framework `Point`.
     */
    static Point toPoint(const QPoint& pt);

    /**
     * @brief Converts a framework point to a Qt point.
     *
     * @param pt Framework point, in the same units.
     * @return The same coordinates as a `QPoint`.
     */
    static QPoint toQPoint(const Point& pt);

    /**
     * @brief Converts a Qt size to the framework's size.
     *
     * @param size Qt size, in whole pixels.
     * @return The same extent as a framework `Size`.
     */
    static Size toSize(const QSize& size);

    /**
     * @brief Converts a framework size to a Qt size.
     *
     * @param size Framework size, in whole pixels.
     * @return The same extent as a `QSize`.
     */
    static QSize toQSize(const Size& size);

    /**
     * @brief Converts the framework's dock areas to Qt's flags.
     *
     * @note Only the four sides are mapped: a value carrying a bit outside `DockAreas` loses it here rather than
     *       widening what the SDK states.
     *
     * @param areas Framework flags.
     * @return The matching `Qt::DockWidgetAreas` bits.
     */
    static Qt::DockWidgetAreas toQDockAreas(DockAreas areas);

    /**
     * @brief Converts Qt's dock-area flags to the framework's.
     *
     * @note Only the four sides are mapped; Qt's combined aliases (`AllDockWidgetAreas`, `DockWidgetArea_Mask`) carry
     *       no bit of their own, so nothing is lost.
     *
     * @param qareas Qt flags.
     * @return The matching framework flags.
     */
    static DockAreas toDockAreas(Qt::DockWidgetAreas qareas);

    /**
     * @brief Converts the framework's dock features to Qt's flags.
     *
     * @note `Closable` is the only feature the SDK models; every other Qt feature is not stated here and stays off.
     *
     * @param features Framework flags.
     * @return The matching `QDockWidget::DockWidgetFeatures` bits.
     */
    static QDockWidget::DockWidgetFeatures toQDockFeatures(DockFeatures features);

    /**
     * @brief Converts Qt's dock-feature flags to the framework's.
     *
     * @note A Qt feature the SDK does not model (`Movable`, `Floatable`) is dropped, not approximated.
     *
     * @param qfeatures Qt flags.
     * @return The matching framework flags.
     */
    static DockFeatures toDockFeatures(QDockWidget::DockWidgetFeatures qfeatures);

    /**
     * @brief Converts a framework string to a Qt string.
     *
     * @param s Framework string to convert.
     * @return The equivalent Qt string.
     */
    static QString toQString(const String& s);

    /**
     * @brief Converts a Qt string to a framework string.
     *
     * @param qs Qt string to convert.
     * @return The equivalent framework string.
     */
    static String fromQString(const QString& qs);
};

VN_APPFWGUI_NS_END

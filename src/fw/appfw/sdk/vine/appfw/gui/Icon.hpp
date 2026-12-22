#pragma once

#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/appfw_global.hpp>

class QIcon;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Icon object: holds a QIcon internally (hidden via Pimpl; the header
 * includes no Qt headers).
 *
 * Used by gui wrapper classes such as RibbonButton/RibbonAction to set icons,
 * so framework headers neither expose nor include Qt. Can be constructed from
 * an existing QIcon or a file path (String).
 *
 * @note This is the only bridge type in the framework that touches QIcon:
 * QIcon is only forward-declared in headers, and code that actually needs
 * QIcon (implementation files) must include <QIcon> itself.
 */
class VN_APPFW_API Icon {
  public:
    Icon();
    explicit Icon(const QIcon& qicon);
    explicit Icon(const String& path);
    Icon(const Icon& other);
    Icon& operator=(const Icon& other);
    ~Icon();

  public:
    /**
     * @brief Builds an icon from inline SVG markup (the form a plugin or document-type registration carries).
     *
     * @details
     * - Rendered once into a square pixmap and wrapped as a QIcon; Qt scales it for the button or row that shows it,
     *   so every inline-SVG fact (plugin icon, document type icon) is drawn by the same rule.
     * - An empty or unusable SVG answers a null icon, so a caller can fall back to its own default (`isNull()`).
     *
     * @param svg Inline SVG document text.
     * @return The icon, or a null icon when @p svg is empty or does not render.
     */
    static Icon fromSvg(const String& svg);

  public:
    /**
     * @brief The underlying QIcon (read-only).
     */
    const QIcon& value() const;

    /**
     * @brief Whether the icon is null.
     */
    bool isNull() const;

    /**
     * @brief Implicitly converts to QIcon.
     */
    operator QIcon() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFWGUI_NS_END

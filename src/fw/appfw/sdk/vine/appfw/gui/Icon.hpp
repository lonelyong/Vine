#pragma once

#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/appfw_global.hpp>

class QIcon;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief How an SVG icon fits the square slot it is drawn in.
 *
 * @details
 * - `margin` is the transparent inset per edge as a fraction of the icon's square side: 0 draws the artwork
 *   full-bleed, 0.1 leaves 10 % on each side. The inset scales with the requested size, so one option holds from a
 *   16 px ribbon button to a 256 px about logo.
 * - Values outside [0, 0.5) are invalid; `Icon::fromSvg()` answers a null icon instead of silently clamping.
 */
struct VN_APPFW_API IconOptions {
    /// Transparent inset per edge as a fraction of the icon square side, in [0, 0.5); 0 is full bleed.
    double margin{ 0.0 };

    /**
     * @brief Whether the two option sets describe the same rendering.
     *
     * @param other Option set to compare with.
     * @return true when every field is equal.
     */
    bool operator==(const IconOptions& other) const = default;
};

/**
 * @brief Icon object: holds a QIcon internally (hidden via Pimpl; the header
 * includes no Qt headers).
 *
 * Used by gui wrapper classes such as RibbonButton/RibbonAction to set icons,
 * so framework headers neither expose nor include Qt. Can be constructed from
 * an existing QIcon or a file path (String); an SVG file or resource keeps its
 * vector form, rendered at each requested size and device pixel ratio.
 *
 * @note This is the only bridge type in the framework that touches QIcon:
 * QIcon is only forward-declared in headers, and code that actually needs
 * QIcon (implementation files) must include <QIcon> itself.
 */
class VN_APPFW_API Icon {
  public:
    /** @brief Creates a null icon. */
    Icon();

    /**
     * @brief Wraps an existing QIcon.
     *
     * @param qicon Qt icon to copy into this bridge.
     */
    explicit Icon(const QIcon& qicon);

    /**
     * @brief Loads an icon from a file or Qt resource path.
     *
     * @details
     * - A path ending in `.svg` (case-insensitive) keeps the SVG source in the framework's vector engine; every other
     *   path is delegated to QIcon(path).
     *
     * @param path File path or Qt resource path.
     */
    explicit Icon(const String& path);

    /**
     * @brief Copies another icon.
     *
     * @param other Icon to copy.
     */
    Icon(const Icon& other);

    /**
     * @brief Replaces this icon with @p other.
     *
     * @param other Icon to copy.
     * @return This icon.
     */
    Icon& operator=(const Icon& other);

    /** @brief Releases the icon. */
    ~Icon();

  public:
    /**
     * @brief Builds a vector icon from inline SVG markup (the form a plugin or document-type registration carries).
     *
     * @details
     * - The returned QIcon keeps the SVG vector: every target size and device pixel ratio rasterizes from the
     *   source with antialiasing, so the same icon stays sharp in a ribbon button, a list row and a HiDPI window.
     * - Equivalent to `fromSvg(svg, IconOptions{})`.
     * - An empty or unusable SVG answers a null icon, so a caller can fall back to its own default (`isNull()`).
     *
     * @param svg Inline SVG document text.
     * @return The icon, or a null icon when @p svg is empty or does not render.
     */
    static Icon fromSvg(const String& svg);

    /**
     * @brief Builds a vector icon from inline SVG markup with explicit fitting options.
     *
     * @details
     * - Same vector construction as fromSvg(svg); @p options states the transparent margin around the artwork.
     * - An empty or unusable SVG, or an invalid option value (see IconOptions), answers a null icon.
     *
     * @param svg Inline SVG document text.
     * @param options Fitting options; the margin must lie in [0, 0.5).
     * @return The icon, or a null icon when @p svg is unusable or @p options is invalid.
     */
    static Icon fromSvg(const String& svg, const IconOptions& options);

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

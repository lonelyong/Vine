#include "ApplicationMark.hpp"

#include <algorithm>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#if defined(Q_OS_WIN)
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#endif

#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QSvgRenderer>
#include <QWidget>

#include <vine/logging/Log.hpp>

#include "SvgIconEngine.hpp"
#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

namespace detail
{

namespace
{

/// The framework's built-in application marks (resource aliases of `src/fw/appfw/res/marks.qrc`).
constexpr char kDefaultMark[]     = ":/appfw/app-mark.svg";
constexpr char kDefaultMarkDark[] = ":/appfw/app-mark-dark.svg";

/// Whether a declared mark path exists and can be loaded: an SVG that parses, or a raster the image reader accepts.
bool isMarkReadable(const std::filesystem::path& path)
{
    if (path.empty()) {
        return false;
    }
    const QString qpath = vn::appfw::detail::toQString(path);
    if (!QFile::exists(qpath)) {
        return false;
    }
    if (qpath.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive)) {
        return QSvgRenderer(qpath).isValid();
    }
    return QImageReader(qpath).canRead();
}

/**
 * @brief Logs an unreadable declared mark path once, so the fallback stays visible to the developer without flooding
 *        the log on every theme switch.
 */
void warnUnreadableMark(const std::filesystem::path& path)
{
    static std::mutex                    mutex;
    static std::set<std::filesystem::path> warned;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!warned.insert(path).second) {
            return;
        }
    }

    const std::u8string bytes = path.u8string();
    const std::string   text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    VN_LOGW("Application mark '{}' is declared but cannot be read; using the fallback mark", text);
}

/// The framework's mark for a theme: the primary colourway is the default also for the theme-neutral window icon.
std::filesystem::path defaultMarkPath(Theme theme)
{
    return std::filesystem::path(theme == Theme::Dark ? kDefaultMarkDark : kDefaultMark);
}

} // namespace

std::filesystem::path resolveMarkPath(const AppInfo& info, Theme theme)
{
    const auto usable = [](const std::filesystem::path& path) {
        if (path.empty()) {
            return false;
        }
        if (isMarkReadable(path)) {
            return true;
        }
        warnUnreadableMark(path);
        return false;
    };

    if (theme == Theme::Dark && usable(info.logo_dark)) {
        return info.logo_dark;
    }
    if (usable(info.logo)) {
        return info.logo;
    }

    const std::filesystem::path fallback = defaultMarkPath(theme);
    return isMarkReadable(fallback) ? fallback : std::filesystem::path();
}

QIcon loadMark(const std::filesystem::path& path)
{
    if (path.empty()) {
        return {};
    }
    return loadIconFromPath(vn::appfw::detail::toQString(path));
}

QIcon themedMark(const AppInfo& info, Theme theme)
{
    return loadMark(resolveMarkPath(info, theme));
}

QIcon windowMark(const AppInfo& info)
{
    return loadMark(resolveMarkPath(info, Theme::Light));
}

void applyNativeWindowIcon(QWidget* window, const QIcon& icon)
{
#if defined(Q_OS_WIN)
    if (window == nullptr || icon.isNull()) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd == nullptr) {
        return;
    }

    const auto make_hicon = [](const QIcon& source, int edge) -> HICON {
        const QImage image = source.pixmap(QSize(edge, edge)).toImage().convertToFormat(QImage::Format_ARGB32);
        return image.isNull() ? nullptr : image.toHICON();
    };

    const HICON big_icon = make_hicon(icon, 256);
    if (big_icon == nullptr) {
        return;
    }
    // The taskbar and title bar draw ICON_SMALL; render it at the window's DPI-scaled 16 px system metric so Windows
    // shows the vector mark 1:1 instead of downscaling a 256 px bitmap with poor small-size filtering.
    const qreal dpr        = window->devicePixelRatioF() > 0.0 ? window->devicePixelRatioF() : 1.0;
    const int   small_edge = std::max(1, qRound(16.0 * dpr));
    const HICON small_icon = make_hicon(icon, small_edge);

    // Windows stores the HICON pointers without copying them; keep every applied handle alive for the process lifetime.
    static std::vector<HICON> retained;
    retained.push_back(big_icon);
    HICON applied_small = big_icon;
    if (small_icon != nullptr) {
        retained.push_back(small_icon);
        applied_small = small_icon;
    }
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big_icon));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(applied_small));
#else
    (void)window;
    (void)icon;
#endif
}

} // namespace detail

VN_APPFWGUI_NS_END

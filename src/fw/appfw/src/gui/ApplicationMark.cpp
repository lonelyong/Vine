#include "ApplicationMark.hpp"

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
#include <QString>
#include <QSvgRenderer>
#include <QWidget>

#include <vine/logging/Log.hpp>

VN_APPFWGUI_NS_BEGIN

namespace detail
{

namespace
{

/// The framework's built-in application marks (resource aliases of `src/fw/appfw/res/marks.qrc`).
constexpr char kDefaultMark[]     = ":/appfw/app-mark.svg";
constexpr char kDefaultMarkDark[] = ":/appfw/app-mark-dark.svg";

/// Converts a mark path to the QString Qt's file and icon APIs take.
QString toQPath(const std::filesystem::path& path)
{
    return QString::fromStdU16String(path.u16string());
}

/// Whether a declared mark path exists and can be loaded: an SVG that parses, or a raster the image reader accepts.
bool isMarkReadable(const std::filesystem::path& path)
{
    if (path.empty()) {
        return false;
    }
    const QString qpath = toQPath(path);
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
    return QIcon(toQPath(path));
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
    const QImage image = icon.pixmap(QSize(256, 256)).toImage().convertToFormat(QImage::Format_ARGB32);
    if (image.isNull()) {
        return;
    }
    const HICON hicon = image.toHICON();
    if (hicon == nullptr) {
        return;
    }
    // Windows stores the HICON pointer without copying it; keep every applied handle alive for the process lifetime.
    static std::vector<HICON> retained;
    retained.push_back(hicon);
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hicon));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hicon));
#else
    (void)window;
    (void)icon;
#endif
}

} // namespace detail

VN_APPFWGUI_NS_END

#include "FileDialogDirectory.hpp"

#include <filesystem>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/RecentDirectories.hpp>

#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

QString fileDialogPathStart(const QString& typed)
{
    if (auto* app = Application::current(); app != nullptr) {
        if (auto* recent = app->recentDirectories(); recent != nullptr) {
            return detail::toQString(recent->startPath(detail::toPath(typed)));
        }
    }
    return typed;
}

void rememberFileDialogPick(const QString& picked)
{
    if (picked.isEmpty()) {
        return;
    }
    if (auto* app = Application::current(); app != nullptr) {
        if (auto* recent = app->recentDirectories(); recent != nullptr) {
            recent->remember(detail::toPath(picked));
        }
    }
}

VN_APPFWGUI_NS_END

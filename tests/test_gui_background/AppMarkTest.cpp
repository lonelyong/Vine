// AppMarkTest.cpp
//
// The application mark declared once in AppInfo::logo serves the window icon and, when SplashConfig::logo is empty,
// the startup frame. Its dark-theme variant (AppInfo::logo_dark) selects the in-app logo when the effective theme is
// dark; the window icon stays the primary mark so it matches the Windows executable icon.

#include <gtest/gtest.h>

#include <QApplication>
#include <QColor>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QStandardPaths>
#include <QWidget>

#include <filesystem>
#include <fstream>
#include <system_error>

#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/BootSplash.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/apps/ProductIdentity.hpp>

namespace
{

TEST(ProductIdentityTest, ProductMarkAndSplashTextComeFromTheIdentity)
{
    const vn::appfw::AppConfig config = vn::apps::productConfig(vn::apps::ProductIdentity{
      .display_name  = u8"Vine Demo",
      .product_id    = u8"demo",
      .description   = u8"Demo product",
      .app_icon      = u8":/app/demo.svg",
      .app_icon_dark = u8":/app/demo-dark.svg",
    });

    EXPECT_TRUE(config.info.name == vn::String(u8"Vine Demo"));
    EXPECT_TRUE(config.info.logo == std::filesystem::path(":/app/demo.svg"));
    EXPECT_TRUE(config.info.logo_dark == std::filesystem::path(":/app/demo-dark.svg"));
    EXPECT_TRUE(config.splash.title == vn::String(u8"Vine Demo"));
    EXPECT_TRUE(config.splash.subtitle == vn::String(u8"Demo product"));
}

TEST(AppMarkTest, WindowIconAndSplashLogoUseTheApplicationMarkAndItsThemeVariant)
{
#if !defined(Q_OS_WIN)
    GTEST_SKIP() << "the window-icon / executable-icon mark is pinned on Windows";
#else
    QStandardPaths::setTestModeEnabled(true);
    static char  arg0[] = "test_gui_background";
    static char* argv[] = { arg0, nullptr };

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "vine_app_mark_test";
    std::error_code             ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path light_path = dir / "light.svg";
    const std::filesystem::path dark_path  = dir / "dark.svg";
    {
        std::ofstream light(light_path);
        light << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48"><rect width="48" height="48" fill="#ff0000"/></svg>)";
        std::ofstream dark(dark_path);
        dark << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48"><rect width="48" height="48" fill="#0000ff"/></svg>)";
    }

    vn::appfw::AppConfig config;
    config.name               = u8"test_gui_background";
    config.config_persistence = vn::appfw::ConfigPersistence::None;
    config.plugins.load       = false;
    config.splash.enabled     = true;
    config.info.name          = u8"App Mark Test";
    config.info.logo          = light_path;
    config.info.logo_dark     = dark_path;

    vn::appfw::gui::GuiApplication application(config, 1, argv);

    const QIcon window_icon = QApplication::windowIcon();
    ASSERT_FALSE(window_icon.isNull()) << "AppInfo::logo becomes the application window/taskbar icon";
    const QImage window_image = window_icon.pixmap(48, 48).toImage();
    ASSERT_FALSE(window_image.isNull());
    EXPECT_EQ(window_image.pixelColor(window_image.width() / 2, window_image.height() / 2), QColor(255, 0, 0))
      << "the window icon is the theme-neutral primary mark";

    auto* splash = application.bootSplash();
    ASSERT_NE(splash, nullptr);
    auto* frame = splash->impl<QWidget>();
    ASSERT_NE(frame, nullptr);

    const QColor expected = application.theme() == vn::appfw::gui::Theme::Dark ? QColor(0, 0, 255) : QColor(255, 0, 0);
    bool         logo_found = false;
    for (auto* label : frame->findChildren<QLabel*>()) {
        const QPixmap pixmap = label->pixmap();
        if (!pixmap.isNull()) {
            const QImage image = pixmap.toImage();
            EXPECT_EQ(image.pixelColor(image.width() / 2, image.height() / 2), expected)
              << "an empty SplashConfig::logo falls back to AppInfo::logo / logo_dark for the active theme";
            logo_found = true;
            break;
        }
    }
    EXPECT_TRUE(logo_found) << "the startup frame did not draw the application mark";

    std::filesystem::remove_all(dir, ec);
#endif
}

} // namespace

#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include <vine/appfw/HostProfile.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // The GUI front end of the test harness product: the shared identity, the about content and the standard boot
    // (crash identity, application, log file, event loop) come from src/apps/common; this translation unit states
    // only what THIS front end is. The product id comes from the build (vn_add_product at the product root) and
    // selects plugins/vine/<id>.
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name  = u8"Vine Test",
        .product_id    = vn::String::fromUtf8(apps::kProductId),
        .description   = u8"Vine framework GUI test harness",
        .app_icon      = u8":/app/vntest.svg",
        .app_icon_dark = u8":/app/vntest-dark.svg",
    });

    // A windowed product shows the startup frame, and it has a render backend: the leaf adds Widgets because a
    // windowed application can build widgets, but a QApplication says nothing about a device (appfw-app-hosts.md 2.3).
    config.splash.enabled    = true;
    config.host.capabilities = fw::HostCapability::Render;

    return apps::runGuiFrontEnd(config, argc, argv);
}

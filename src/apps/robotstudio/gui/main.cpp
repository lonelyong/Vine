#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include <vine/appfw/HostProfile.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // Robot Studio is one product with ONE front end: the process identity, data directory, user preference and about
    // content come from src/apps/common, and this translation unit states only what this front end is. The product id
    // comes from the build (vn_add_product at the product root) and selects plugins/vine/<id>.
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name  = u8"Vine Robot Studio",
        .product_id    = vn::String::fromUtf8(apps::kProductId),
        .description   = u8"Vine robot device and workcell studio",
        .app_icon      = u8":/app/robotstudio.svg",
        .app_icon_dark = u8":/app/robotstudio-dark.svg",
    });

    // The two declarations this GUI product makes for itself: it shows the startup frame, and it has a render backend
    // (the leaf adds Widgets; a QApplication says nothing about a device, appfw-app-hosts.md 2.3).
    config.splash.enabled    = true;
    config.host.capabilities = fw::HostCapability::Render;

    return apps::runGuiFrontEnd(config, argc, argv);
}

#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include <vine/appfw/HostProfile.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // Mesh Studio is one product with two front ends: the process identity, data directory, user preference and the
    // about content come from src/apps/common, and this translation unit states only what the GUI front end is. The
    // product id comes from the build (vn_add_product at the product root) and selects plugins/vine/<id>, so the
    // source never repeats it.
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name  = u8"Vine Mesh Studio",
        .product_id    = vn::String::fromUtf8(apps::kProductId),
        .description   = u8"Vine mesh inspection and processing",
        .app_icon      = u8":/app/meshstudio.svg",
        .app_icon_dark = u8":/app/meshstudio-dark.svg",
    });

    // Two declarations a GUI product makes for itself: it shows the startup frame, and it has a render backend - the
    // leaf adds Widgets because a windowed application can build widgets, but a QApplication says nothing about a
    // device (appfw-app-hosts.md 2.3).
    config.splash.enabled    = true;
    config.host.capabilities = fw::HostCapability::Render;

    // The standard boot (crash identity, application, log file, event loop) is one framework-owned sequence in the
    // app-support unit, not five steps copied into every front end.
    return apps::runGuiFrontEnd(config, argc, argv);
}

#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include <vine/appfw/HostProfile.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // BrepStudio is one product with one GUI front end; its identity and standard boot come from the shared
    // app-support unit, and the product id is read from the build so it cannot disagree with the installed root.
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name  = u8"Vine BRep Studio",
        .product_id    = vn::String::fromUtf8(apps::kProductId),
        .description   = u8"Vine B-rep inspection and editing",
        .app_icon      = u8":/app/brepstudio.svg",
        .app_icon_dark = u8":/app/brepstudio-dark.svg",
    });

    config.splash.enabled    = true;
    config.host.capabilities = fw::HostCapability::Render;

    return apps::runGuiFrontEnd(config, argc, argv);
}

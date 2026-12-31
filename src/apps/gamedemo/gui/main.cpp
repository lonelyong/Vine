#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include <vine/appfw/HostProfile.hpp>

namespace fw   = vn::appfw;
namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // The GUI front end of GameDemo: identity, about content and the standard boot come from src/apps/common; this
    // translation unit states only what THIS front end is. The product id comes from the build (vn_add_product at the
    // product root) and selects plugins/vine/gamedemo.
    fw::AppConfig config = apps::productConfig(apps::ProductIdentity{
        .display_name  = u8"Game Demo",
        .product_id    = vn::String::fromUtf8(apps::kProductId),
        .description   = u8"First-person walking demo in a generated 3D plaza",
        .app_icon      = u8":/app/gamedemo.svg",
    });

    config.splash.enabled    = true;
    config.host.capabilities = fw::HostCapability::Render;

    return apps::runGuiFrontEnd(config, argc, argv);
}

#include <span>

#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

#include "CliActions.hpp"

namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // Mesh Studio's console front end: the same product as the GUI front end (the id comes from the product root one
    // directory up), so a product plugin installed once serves both. The shared identity and the standard console boot
    // - pre-boot version / help actions, crash identity, host, log level, exit codes - live in the app-support unit; this
    // translation unit states only what THIS front end is.
    const auto actions = meshstudio::cli::cliActions();
    return apps::runCliFrontEnd(
        apps::productConfig(apps::ProductIdentity{
            .display_name = u8"Vine Mesh Studio CLI",
            .product_id   = vn::String::fromUtf8(apps::kProductId),
            .description  = u8"Vine mesh conversion and processing",
        }),
        argc,
        argv,
        std::span<const vn::appfw::CliProductAction>(actions));
}

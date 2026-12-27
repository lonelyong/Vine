#include <vine/String.hpp>

#include <vine/apps/BuildProductId.hpp>
#include <vine/apps/ProductIdentity.hpp>
#include <vine/apps/ProductRun.hpp>

namespace apps = vn::apps;

int main(int argc, char** argv)
{
    // The console front end of the test harness product: the shared identity and the standard console boot - pre-boot
    // version / help actions, crash identity, host, log level, exit codes - live in the app-support unit; this translation
    // unit states only what THIS front end is. The id comes from the build at the product root.
    return apps::runCliFrontEnd(
        apps::productConfig(apps::ProductIdentity{
            .display_name = u8"Vine Test CLI",
            .product_id   = vn::String::fromUtf8(apps::kProductId),
            .description  = u8"Vine framework console test harness",
        }),
        argc,
        argv);
}

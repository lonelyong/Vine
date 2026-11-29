#include <vine/apps/ProductIdentity.hpp>

#include <string>

namespace vn::apps {

namespace {

/// The process name every front end shares: one data directory, one plugin registration set, one user preference.
constexpr char kProductName[] = "Vine";

} // namespace

appfw::AppConfig productConfig(const ProductIdentity& identity)
{
    appfw::AppConfig config;
    config.name       = String::fromUtf8(kProductName);
    config.product_id = identity.product_id;

    appfw::AppInfo& info = config.info;
    info.name            = identity.display_name;
    // The build system owns the version (project(Vine VERSION ...)); the unit is the one place a front end reads it.
    info.version     = String::fromUtf8(VN_PRODUCT_VERSION);
    info.description = identity.description;
    info.copyright   = String(u8"© 2026 Vine");
    info.license     = String(u8"MIT");
    info.homepage    = String(u8"https://github.com/zuijiuzhou/Vine");
    info.issues_url  = String(u8"https://github.com/zuijiuzhou/Vine/issues");
    info.credits     = String(u8"Qt 6 \nEigen 3 \nwolfSSL \nSARibbon \nDockingPanes \nspdlog \ngtest");
    return config;
}

String buildKind()
{
#ifdef NDEBUG
    return u8"Release";
#else
    return u8"Debug";
#endif
}

String crashIdentityLine(const appfw::AppInfo& info)
{
    std::string line = info.name.as_std_str();
    if (!info.version.empty()) {
        line += ' ';
        line += info.version.as_std_str();
    }
    line += " (";
    line += buildKind().as_std_str();
    line += ')';
    return String::fromUtf8(line);
}

} // namespace vn::apps

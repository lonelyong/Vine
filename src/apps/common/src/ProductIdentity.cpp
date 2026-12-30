#include <vine/apps/ProductIdentity.hpp>

#include <string>

#include <QCoreApplication>

namespace vn::apps {

namespace {

/// The process name every front end shares: one data directory, one plugin registration set, one user preference.
constexpr char kProductName[] = "Vine";

/**
 * @brief Returns the compiler this build used, as one "about" detail value.
 *
 * @return Version text of the compiler that compiled this translation unit.
 */
String compilerInfo()
{
#if defined(_MSC_VER)
    return String::fromUtf8(("MSVC " + std::to_string(_MSC_VER)).c_str());
#elif defined(__clang__)
    return String::fromUtf8(__clang_version__);
#elif defined(__GNUC__)
    return String::fromUtf8(__VERSION__);
#else
    return u8"unknown";
#endif
}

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
    // A declared mark is the product's own resource (compiled into its GUI front end, so it is registered before any
    // plugin loads). An identity that declares none leaves the mark empty: the framework's built-in mark applies at
    // read time, so the front end never names a path whose resource may not exist yet (appfw-app-info.md 2.5).
    info.logo      = std::filesystem::path(identity.app_icon.as_std_u8str());
    info.logo_dark = std::filesystem::path(identity.app_icon_dark.as_std_u8str());
    info.build_facts       = buildFacts();
    // The startup frame shows the product's own display name and one-line description rather than the shared process
    // name, when a GUI front end enables it.
    config.splash.title    = identity.display_name;
    config.splash.subtitle = identity.description;
    return config;
}

std::vector<appfw::AppInfoRow> buildFacts()
{
    return {
        appfw::AppInfoRow{ .label = String(u8"Qt"), .value = String::fromUtf8(qVersion()) },
        appfw::AppInfoRow{ .label = String(u8"Compiler"), .value = compilerInfo() },
        appfw::AppInfoRow{ .label = String(u8"Build"), .value = buildKind() },
    };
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

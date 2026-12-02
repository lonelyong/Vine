// T32 fixture: a plugin built for a product domain, not for the shared root.
//
// It is discovered only by a product whose AppConfig::product_id is "vntest" (the fixture's directory is
// plugins/vine/vntest), and it links libcli_fixture_dep from <build>/lib - a library no other module in the
// process has loaded. A plugin shown as "loaded" in `vntest-cli --list-plugins` therefore proved two independent facts:
// the product root is scanned, and its RUNPATH reaches the same lib/ the shared root reaches.
//
// This fixture is built only by tests/test_cli and carries NO_INSTALL: it must never reach a distribution.
#include <string>

#include <vine/String.hpp>
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/plugin_export.hpp>

#include "FixtureDep.hpp"
#include "PrivateDep.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief The plugin class: no commands, no services; the deployment rule is the subject.
 */
class CliProductFixture : public Plugin {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(CliProductFixture, Plugin)

// Dynamic metadata: the description is built from what the plugin links (the private dependency this fixture proves),
// which is not a constant expression - so this module carries no metadata blob and is discovered by loading it. That
// is also the case that keeps the fallback path honest.
VN_DECLARE_PLUGIN_DYNAMIC(CliProductFixture,
                  u8"7d2c9b61-4e8a-4f0b-9c35-1a6d5e8f2b47",
                  u8"cli_product_fixture",
                  u8"CLI product fixture",
                  u8"1.0.0",
                  u8"1.0.0",
                  String::fromUtf8(std::string(vn::cli_fixture::dependencyGreeting()) + " | " + vn::cli_fixture::privateGreeting()),
                  u8"Vine tests",
                  u8"",
                  u8"",
                  u8"",
                  {})

VN_APPFW_NS_END

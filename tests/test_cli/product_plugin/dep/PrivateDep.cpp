#include "PrivateDep.hpp"

namespace vn::cli_fixture {

const char* privateGreeting()
{
    return "resolved from the plugin's own directory";
}

} // namespace vn::cli_fixture

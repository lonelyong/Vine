#include "FixtureDep.hpp"

namespace vn::cli_fixture {

const char* dependencyGreeting()
{
    return "resolved from lib/ through the product root RUNPATH";
}

} // namespace vn::cli_fixture

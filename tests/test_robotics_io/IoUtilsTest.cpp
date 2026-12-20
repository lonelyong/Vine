#include <gtest/gtest.h>

#include <string>

#include "IoUtils.hpp"

using vn::robotics::io::detail::appendWarning;

// A payload longer than any small-string optimization window, so the formatted text really lives in a heap allocation:
// the one-byte overflow this formatter used to write is then visible to ASan instead of hidden inside the object.
namespace
{

constexpr const char* kLongPayload = "a payload that does not fit in the small string buffer";

} // namespace

TEST(IoUtilsTest, AppendWarningWritesTheExactText)
{
    std::string msgs;
    appendWarning(msgs, "value %s (%d)", kLongPayload, 42);
    EXPECT_EQ(msgs, std::string("value ") + kLongPayload + " (42)");

    // A second warning starts on its own line and does not lose either message.
    appendWarning(msgs, "%s", "second warning with a different but equally long payload");
    EXPECT_EQ(msgs, std::string("value ") + kLongPayload + " (42)\nsecond warning with a different but equally long payload");
}

TEST(IoUtilsTest, AppendWarningOfAnEmptyMessageAppendsNothing)
{
    std::string msgs;
    appendWarning(msgs, "%s", "");
    EXPECT_TRUE(msgs.empty());
}

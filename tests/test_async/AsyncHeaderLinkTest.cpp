#include <vine/async/When.hpp>

#include <gtest/gtest.h>

#include <utility>
#include <vector>

// The second translation unit that includes When.hpp: its non-template definitions must be inline
// or linking test_async fails with duplicate symbols.
TEST(AsyncHeaderLinkTest, WhenHeaderCanBeIncludedFromASecondTranslationUnit)
{
    std::vector<vn::async::Task<void>> tasks;
    EXPECT_NO_THROW(vn::async::whenAll(std::move(tasks)).result());
}

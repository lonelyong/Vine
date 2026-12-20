#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "TextTable.hpp"

namespace
{

using vn::appfw::detail::textDisplayWidth;
using vn::appfw::detail::textTable;
using vn::appfw::detail::TextTableColumn;
using vn::appfw::detail::TextTableRow;

} // namespace

TEST(TextTableTest, ColumnsFitTheBudgetAndTheRestBecomeNotes)
{
    const TextTableColumn columns[]{ { "NAME", "name", false },
                                     { "VERSION", "version", false },
                                     { "STATE", "state", false } };
    const TextTableRow    rows[]{ { { "app_shell", "1.2.3", "loaded" }, {} } };

    // Wide enough for every short fact: three columns, the last one unpadded (no trailing spaces anywhere).
    EXPECT_EQ(textTable(columns, rows, 80), "NAME       VERSION  STATE\napp_shell  1.2.3    loaded\n");

    // Narrow: the state no longer fits beside the two facts and is printed under the row, named as declared.
    EXPECT_EQ(textTable(columns, rows, 20), "NAME       VERSION\napp_shell  1.2.3\n  state: loaded\n");
}

TEST(TextTableTest, TheFirstColumnIsTheRowIdentityAndIsAlwaysKept)
{
    const TextTableColumn columns[]{ { "NAME", "name", false }, { "STATE", "state", false } };
    const TextTableRow    rows[]{ { { "a_very_long_plugin_name", "loaded" }, {} } };

    // The name alone exceeds the budget: it stays (data over alignment) and the medium wraps that one line, instead of
    // separating a row from its name.
    EXPECT_EQ(textTable(columns, rows, 10), "NAME\na_very_long_plugin_name\n  state: loaded\n");
}

TEST(TextTableTest, ALineBreakSendsTheWholeColumnUnderEveryRow)
{
    const TextTableColumn columns[]{ { "NAME", "name", false }, { "NOTE", "note", false } };
    const TextTableRow    rows[]{ { { "a", "one\ntwo" }, {} }, { { "b", "three" }, {} } };

    // One multi-line value makes the column a note for the whole table; the value keeps its lines, indented further.
    EXPECT_EQ(textTable(columns, rows, 80), "NAME\na\n  note: one\n    two\nb\n  note: three\n");
}

TEST(TextTableTest, RowNotesFollowTheStackedCells)
{
    const TextTableColumn columns[]{ { "NAME", "name", false } };
    const TextTableRow    rows[]{ { { "app" }, { { "path", "/opt/app.so" } } } };

    EXPECT_EQ(textTable(columns, rows, 80), "NAME\napp\n  path: /opt/app.so\n");
}

TEST(TextTableTest, AnEmptyRowListRendersNothing)
{
    const TextTableColumn columns[]{ { "NAME", "name", false } };
    EXPECT_TRUE(textTable(columns, {}, 80).empty()) << "\"none\" is a word the caller states, not a header of nothing";
}

TEST(TextTableTest, DisplayWidthCountsCjkAsTwoColumns)
{
    EXPECT_EQ(textDisplayWidth("ab"), 2U);
    EXPECT_EQ(textDisplayWidth("演示"), 4U) << "one CJK glyph occupies two display columns";
}

// TextConversionTest.cpp
//
// The module has ONE conversion between the framework's text and the Qt type a host takes, in each direction, and
// these cases pin what "one" means: every code unit crosses unchanged (a non-ASCII text is not re-encoded,
// an embedded NUL does not end it), and a document's encoded bytes come back as the same text.
//
// The header is included from src/ the way FormatTest includes its subject: TextConversion.hpp is appfw-private,
// because the Qt types it converts to are the host's detail and not part of the installed SDK.

#include <gtest/gtest.h>

#include <QByteArray>
#include <QString>

#include <vine/String.hpp>

#include "TextConversion.hpp"

using vn::String;
using vn::appfw::detail::fromQByteArray;
using vn::appfw::detail::fromQString;
using vn::appfw::detail::toQByteArray;
using vn::appfw::detail::toQString;

TEST(TextConversionTest, ATextCrossesTheBoundaryUnchanged)
{
    // Chinese, a combining sequence and an emoji: each must survive the UTF-8 boundary, whatever code units it needs.
    const String text(u8"插件 é 🚀");

    EXPECT_EQ(fromQString(toQString(text)), text);
    EXPECT_EQ(fromQByteArray(toQByteArray(text)), text);
}

TEST(TextConversionTest, AnEmbeddedNulIsPartOfTheText)
{
    // The length travels with the text, so a conversion that stopped at the first NUL would answer u8"a" here.
    const String text(u8"a\0b", 3);

    EXPECT_EQ(fromQString(toQString(text)), text);
    EXPECT_EQ(fromQByteArray(toQByteArray(text)), text);
}

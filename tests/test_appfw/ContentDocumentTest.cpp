#include <gtest/gtest.h>

#include <vine/appfw/ContentDocument.hpp>

namespace
{

/**
 * @brief The smallest content document: no content of its own, so the base's dirty/broadcast contract is all it shows.
 */
class TestContentDocument : public vn::appfw::ContentDocument {
  public:
    vn::String typeId() const override
    {
        return u8"content_test";
    }

    vn::String title() const override
    {
        return u8"Content test";
    }

    // The base keeps these protected, which is the point: only the type decides when content changed.
    using vn::appfw::ContentDocument::adoptContent;
    using vn::appfw::ContentDocument::markClean;
};

} // namespace

TEST(ContentDocumentTest, ANewDocumentIsCleanAndAnnouncesNothing)
{
    TestContentDocument document;
    int                 announcements = 0;
    const auto          connection    = document.changed.connect([&announcements](vn::appfw::ContentDocument&) { ++announcements; });

    EXPECT_FALSE(document.isDirty());
    EXPECT_EQ(0, announcements);
}

TEST(ContentDocumentTest, OneCommitMarksDirtyAndAnnouncesOnce)
{
    TestContentDocument document;
    int                 announcements = 0;
    const auto          connection    = document.changed.connect([&announcements](vn::appfw::ContentDocument&) { ++announcements; });

    document.commitChange();

    EXPECT_TRUE(document.isDirty());
    EXPECT_EQ(1, announcements);
}

TEST(ContentDocumentTest, AdoptionClearsDirtyAndAnnouncesOnce)
{
    TestContentDocument document;
    int                 announcements = 0;
    const auto          connection    = document.changed.connect([&announcements](vn::appfw::ContentDocument&) { ++announcements; });

    document.commitChange();
    announcements = 0;

    document.adoptContent();

    EXPECT_FALSE(document.isDirty());
    EXPECT_EQ(1, announcements);
}

TEST(ContentDocumentTest, MarkingCleanAfterASaveAnnouncesNothing)
{
    TestContentDocument document;
    int                 announcements = 0;
    const auto          connection    = document.changed.connect([&announcements](vn::appfw::ContentDocument&) { ++announcements; });

    document.commitChange();
    announcements = 0;

    document.markClean();

    EXPECT_FALSE(document.isDirty());
    EXPECT_EQ(0, announcements);
}

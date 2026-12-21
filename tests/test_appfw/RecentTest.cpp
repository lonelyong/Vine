// RecentTest.cpp
//
// The two "recent" services an application owns (RecentDocuments, RecentDirectories). What the cases pin:
//   1. a remembered entry moves to the front, one source is one row, the list is bounded;
//   2. the list is persisted per product through the configuration, and an unreadable entry is skipped;
//   3. a document that opens with a source is recorded automatically, one without a source is not;
//   4. reopening is the opener the product registered: its command with the source address as the declared argument;
//   5. the last directory: the caller's suggestion wins, a bare name lands in the last directory, a pick is stored.

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/RecentDirectories.hpp>
#include <vine/appfw/RecentDocuments.hpp>

namespace
{

/// The payload the test opener accepts (the private protocol between whoever opens and the type).
struct RecentTestPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// Address the document records as its source; empty = a document with no source.
    vn::String source_address;

    /// Title the document reports.
    vn::String title;
};

VN_OBJECT_META_IMPL(RecentTestPayload, vn::Object)

/**
 * @brief The document type the test opener builds: it records the payload's source and title.
 */
class RecentTestDocument final : public vn::appfw::Document {
  public:
    RecentTestDocument(vn::String title, vn::appfw::DocumentSource source)
      : title_(std::move(title))
    {
        setSource(std::move(source));
    }

    static constexpr const char8_t* kTypeId = u8"model";

    vn::String typeId() const override
    {
        return kTypeId;
    }

    vn::String title() const override
    {
        return title_;
    }

    bool isDirty() const override
    {
        return false;
    }

  private:
    vn::String title_;
};

/**
 * @brief Registers the test document type and the opener that builds it from RecentTestPayload.
 *
 * @param documents Manager the type and its opener are registered with.
 */
void registerOpenableType(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = RecentTestDocument::kTypeId;
    documents.registerType(registration);

    documents.registerOpener<RecentTestPayload>({
      .type_id = RecentTestDocument::kTypeId,
      .open    = [](const RecentTestPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          vn::appfw::DocumentSource source;
          if (!payload.source_address.empty()) {
              source = vn::appfw::fileSource(std::filesystem::path(payload.source_address.as_std_u8str()));
          }
          return std::make_unique<RecentTestDocument>(payload.title, std::move(source));
      },
    });
}

/**
 * @brief An entry for a file source: the shape remember() takes from a product.
 */
vn::appfw::RecentDocument fileEntry(const vn::String& name, const vn::String& type_id = u8"model")
{
    vn::appfw::RecentDocument entry;
    entry.source  = vn::appfw::fileSource(std::filesystem::path(name.as_std_u8str()));
    entry.type_id = type_id;
    entry.title   = name;
    return entry;
}

/**
 * @brief A fresh temporary directory that the scope removes again.
 */
class TempDirectory {
  public:
    explicit TempDirectory(const char8_t* name)
      : path_(std::filesystem::temp_directory_path() / std::filesystem::path(name))
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
        std::filesystem::create_directories(path_, error);
    }

    ~TempDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    const std::filesystem::path& path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

} // namespace

TEST(RecentDocumentsTest, RememberingMovesToFrontDeduplicatesAndBounds)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;
    vn::appfw::RecentDocuments recent(&config, &documents, u8"test");

    recent.remember(fileEntry(u8"a.stl"));
    recent.remember(fileEntry(u8"b.stl"));
    ASSERT_EQ(recent.entries().size(), 2u);
    EXPECT_EQ(recent.entries()[0].source.address, u8"b.stl") << "the most recent entry comes first";
    EXPECT_EQ(recent.entries()[1].source.address, u8"a.stl");

    // The same source again moves to the front instead of adding a second row, whichever title it carries now.
    recent.remember(fileEntry(u8"a.stl", u8"model"));
    ASSERT_EQ(recent.entries().size(), 2u);
    EXPECT_EQ(recent.entries()[0].source.address, u8"a.stl");

    // An entry with no source is not a document one could reopen.
    recent.remember(vn::appfw::RecentDocument{});
    EXPECT_EQ(recent.entries().size(), 2u);

    // Bounded: the oldest entries fall off past kMaxEntries.
    vn::String newest;
    for (std::size_t i = 0; i < vn::appfw::RecentDocuments::kMaxEntries + 3; ++i) {
        newest = u8"file_";
        newest += vn::String::fromUtf8(std::to_string(i));
        newest += u8".stl";
        recent.remember(fileEntry(newest));
    }
    EXPECT_EQ(recent.entries().size(), vn::appfw::RecentDocuments::kMaxEntries);
    EXPECT_EQ(recent.entries().front().source.address, newest) << "the newest entry is the one remembered last";
}

TEST(RecentDocumentsTest, ChangedFiresOnlyWhenTheListChanged)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;
    vn::appfw::RecentDocuments recent(&config, &documents, u8"test");

    int changes = 0;
    recent.changed.connect([&changes](vn::appfw::RecentDocuments&, vn::EventArgs&) { ++changes; }).detach();

    recent.remember(fileEntry(u8"a.stl"));
    EXPECT_EQ(changes, 1);

    // Already the newest entry, unchanged: nothing happened.
    recent.remember(fileEntry(u8"a.stl"));
    EXPECT_EQ(changes, 1);

    recent.remember(fileEntry(u8"b.stl"));
    EXPECT_EQ(changes, 2);

    recent.clear();
    EXPECT_EQ(changes, 3);
    EXPECT_TRUE(recent.empty());

    recent.clear();
    EXPECT_EQ(changes, 3) << "clearing an empty list changes nothing";
}

TEST(RecentDocumentsTest, TheListIsPersistedPerProduct)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;

    {
        vn::appfw::RecentDocuments recent(&config, &documents, u8"meshstudio");
        recent.remember(fileEntry(u8"a.stl"));
        recent.remember(fileEntry(u8"b.stl"));
    }

    EXPECT_EQ(vn::appfw::RecentDocuments::configKey(u8"meshstudio"), u8"files.recent.meshstudio");
    EXPECT_EQ(vn::appfw::RecentDocuments::configKey(u8""), u8"files.recent");
    EXPECT_TRUE(config.getStringArray(vn::appfw::RecentDocuments::configKey(u8"robotstudio")).empty())
        << "another product's list is a different key";

    // A new service over the same configuration reads back what the previous one wrote, in order.
    vn::appfw::RecentDocuments restored(&config, nullptr, u8"meshstudio");
    ASSERT_EQ(restored.entries().size(), 2u);
    EXPECT_EQ(restored.entries()[0], fileEntry(u8"b.stl"));
    EXPECT_EQ(restored.entries()[1], fileEntry(u8"a.stl"));

    // An entry that does not read back as a recorded document is skipped; the rest of the list is still there.
    const vn::String key = vn::appfw::RecentDocuments::configKey(u8"meshstudio");
    std::vector<vn::String> stored = config.getStringArray(key);
    stored.insert(stored.begin(), vn::String(u8"{ not a recorded entry"));
    config.setStringArray(key, stored);

    vn::appfw::RecentDocuments tolerant(&config, nullptr, u8"meshstudio");
    EXPECT_EQ(tolerant.entries().size(), 2u) << "the unreadable entry is skipped, the readable ones stay";
}

TEST(RecentDocumentsTest, AnOpenedDocumentWithASourceIsRecorded)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;
    registerOpenableType(documents);
    vn::appfw::RecentDocuments recent(&config, &documents, u8"test");

    RecentTestPayload with_source;
    with_source.source_address = u8"cube.stl";
    with_source.title          = u8"cube.stl";
    ASSERT_NE(documents.open(&with_source), nullptr);

    ASSERT_EQ(recent.entries().size(), 1u);
    EXPECT_EQ(recent.entries()[0].type_id, u8"model");
    EXPECT_EQ(recent.entries()[0].title, u8"cube.stl");
    EXPECT_EQ(recent.entries()[0].source.address, u8"cube.stl");

    // A document with no source cannot be reopened: nothing to record.
    RecentTestPayload without_source;
    without_source.title = u8"scratch";
    ASSERT_NE(documents.open(&without_source), nullptr);
    EXPECT_EQ(recent.entries().size(), 1u);
}

TEST(RecentDocumentsTest, RememberingADocumentRecordsItsSourceTypeAndTitle)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;
    vn::appfw::RecentDocuments recent(&config, &documents, u8"test");

    // The save-as half: the document now has a source it did not have before.
    RecentTestDocument saved(u8"saved.stl", vn::appfw::fileSource(std::filesystem::path(u8"saved.stl")));
    recent.remember(saved);
    ASSERT_EQ(recent.entries().size(), 1u);
    EXPECT_EQ(recent.entries()[0].source.address, u8"saved.stl");
    EXPECT_EQ(recent.entries()[0].type_id, vn::String(RecentTestDocument::kTypeId));
    EXPECT_EQ(recent.entries()[0].title, u8"saved.stl");

    // A document with no source is ignored.
    RecentTestDocument scratch(u8"scratch", vn::appfw::DocumentSource{});
    recent.remember(scratch);
    EXPECT_EQ(recent.entries().size(), 1u);
}

TEST(RecentDocumentsTest, ReopeningIsTheRegisteredOpener)
{
    vn::appfw::ConfigManager   config;
    vn::appfw::DocumentManager documents;
    vn::appfw::RecentDocuments recent(&config, &documents, u8"test");

    EXPECT_EQ(recent.openerFor(u8"model"), nullptr);
    EXPECT_TRUE(recent.registerOpener(u8"model", u8"open_mesh", u8"input"));
    EXPECT_FALSE(recent.registerOpener(u8"model", u8"open_other", u8"input")) << "one opener per type";
    EXPECT_FALSE(recent.registerOpener(u8"", u8"open_mesh", u8"input"));
    EXPECT_FALSE(recent.registerOpener(u8"scene", u8"", u8"input"));
    EXPECT_FALSE(recent.registerOpener(u8"scene", u8"open_scene", u8""));

    const vn::appfw::RecentDocument entry = fileEntry(u8"/data/cube.stl");
    const std::optional<vn::appfw::RecentReopen> reopened = recent.reopenFor(entry);
    ASSERT_TRUE(reopened.has_value());
    EXPECT_EQ(reopened->command, u8"open_mesh");
    ASSERT_TRUE(reopened->arguments.value<vn::String>(u8"input").has_value());
    EXPECT_EQ(*reopened->arguments.value<vn::String>(u8"input"), entry.source.address);

    // A type without an opener has nothing to dispatch; so does an entry without a source.
    vn::appfw::RecentDocument unknown = fileEntry(u8"/data/cube.stl", u8"unknown");
    EXPECT_FALSE(recent.reopenFor(unknown).has_value());
    EXPECT_FALSE(recent.reopenFor(vn::appfw::RecentDocument{}).has_value());

    // Registering an opener changes what a recent entry reopens to, so it fires changed.
    int changes = 0;
    recent.changed.connect([&changes](vn::appfw::RecentDocuments&, vn::EventArgs&) { ++changes; }).detach();
    EXPECT_TRUE(recent.registerOpener(u8"scene", u8"open_scene", u8"input"));
    EXPECT_EQ(changes, 1);
}

TEST(RecentDirectoriesTest, TheStartPathPrefersTheSuggestionThenTheLastDirectory)
{
    TempDirectory               dir(u8"vine_recent_directories_test");
    vn::appfw::ConfigManager    config;
    vn::appfw::RecentDirectories recent(&config, u8"meshstudio");

    EXPECT_TRUE(recent.lastDirectory().empty());
    EXPECT_TRUE(recent.startPath().empty());
    EXPECT_EQ(recent.startPath(std::filesystem::path(u8"cube.stl")), std::filesystem::path(u8"cube.stl"))
        << "no last directory yet: a bare name is used as it stands";

    const std::filesystem::path elsewhere = dir.path() / u8"elsewhere" / u8"cube.stl";
    EXPECT_EQ(recent.startPath(elsewhere), elsewhere) << "a suggestion with a parent is the caller's answer";

    // A picked file contributes its directory.
    recent.remember(dir.path() / u8"cube.stl");
    EXPECT_EQ(recent.lastDirectory(), dir.path());
    EXPECT_EQ(recent.startPath(), dir.path());
    EXPECT_EQ(recent.startPath(std::filesystem::path(u8"cube.stl")), dir.path() / u8"cube.stl")
        << "a bare name lands in the last directory";
    EXPECT_EQ(recent.startPath(elsewhere), elsewhere) << "the suggestion still wins over the last directory";

    // A picked directory is the directory itself (a directory picker).
    const std::filesystem::path nested = dir.path() / u8"nested";
    std::error_code             error;
    std::filesystem::create_directories(nested, error);
    recent.remember(nested);
    EXPECT_EQ(recent.lastDirectory(), nested);

    // A bare name records nothing: there is no directory to remember.
    recent.remember(std::filesystem::path(u8"scratch.stl"));
    EXPECT_EQ(recent.lastDirectory(), nested);

    // The recorded directory is checked: one that is gone answers empty instead of opening at nothing.
    std::filesystem::remove_all(dir.path(), error);
    EXPECT_TRUE(recent.lastDirectory().empty());
    EXPECT_EQ(recent.startPath(std::filesystem::path(u8"cube.stl")), std::filesystem::path(u8"cube.stl"));
}

TEST(RecentDirectoriesTest, TheDirectoryIsProductScopedAndPersisted)
{
    TempDirectory               dir(u8"vine_recent_directories_product_test");
    vn::appfw::ConfigManager    config;
    {
        vn::appfw::RecentDirectories recent(&config, u8"meshstudio");
        recent.remember(dir.path());
    }

    EXPECT_EQ(vn::appfw::RecentDirectories::configKey(u8"meshstudio"), u8"files.last_directory.meshstudio");
    EXPECT_EQ(vn::appfw::RecentDirectories::configKey(u8""), u8"files.last_directory");

    // A new service over the same configuration reads the recorded directory back.
    vn::appfw::RecentDirectories restored(&config, u8"meshstudio");
    EXPECT_EQ(restored.lastDirectory(), dir.path());

    // Another product has its own place: one product's dialog does not start where another product's user was last.
    vn::appfw::RecentDirectories other(&config, u8"robotstudio");
    EXPECT_TRUE(other.lastDirectory().empty());
}

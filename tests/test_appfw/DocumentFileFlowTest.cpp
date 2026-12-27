// DocumentFileFlowTest.cpp
//
// The `file` scheme's flow over the registered formats (appfw-document-model.md 2.12, F10):
//   1. openFilters / saveFilters list the formats that carry a file suffix, in the flow's order (the recorded format
//      first for a save), and skip suffix-less or capability-mismatched formats;
//   2. readerForSource / writableFormatForPath resolve a file source or path by its suffix, and refuse a non-file
//      scheme, a missing suffix and a suffix no suitable format claims;
//   3. the suffix texts and suffixOf name the same constraints for refusal sentences;
//   4. readerForOpen() is the one open-request ladder: a named format first (any scheme, suffix not read), otherwise
//      the file suffix (type-scoped or app-wide), with no suffix fallback for a named format that does not resolve.

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/UserIO.hpp>

namespace
{

/// Registers a type whose content callback exists: a writable format needs one.
bool registerFlowType(vn::appfw::DocumentManager& manager, const char8_t* type_id)
{
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = type_id;
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> { return nullptr; };
    return manager.registerType(type);
}

/// Registers one format of a type; `read` and `write` are present according to the flags.
bool registerFlowFormat(vn::appfw::DocumentManager& manager, const char8_t* type_id, const char8_t* name,
                        std::vector<vn::String> extensions, bool readable, bool writable)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = type_id;
    format.name       = name;
    format.extensions = std::move(extensions);
    if (readable) {
        format.read = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
            return nullptr;
        };
    }
    if (writable) {
        format.write = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    }
    return manager.registerFormat(format);
}

/// The labels of a filter list, in order.
std::vector<vn::String> filterLabels(const std::vector<vn::appfw::UserIO::FileFilter>& filters)
{
    std::vector<vn::String> labels;
    labels.reserve(filters.size());
    for (const vn::appfw::UserIO::FileFilter& filter : filters) {
        labels.push_back(filter.label);
    }
    return labels;
}

} // namespace

TEST(DocumentFileFlowTest, FiltersFollowTheFormatsAndCapabilities)
{
    vn::appfw::DocumentManager manager;
    constexpr char8_t         kType[] = u8"file_flow";
    ASSERT_TRUE(registerFlowType(manager, kType));

    // Registration order is the listing order; only readable / writable formats with a file suffix are offered.
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"only_write", { vn::String(u8"w") }, false, true));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"read_no_ext", {}, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"write_no_ext", {}, false, true));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"alpha", { vn::String(u8"alpha"), vn::String(u8"a") }, true, true));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"beta", { vn::String(u8"b") }, true, true));

    const std::vector<vn::appfw::UserIO::FileFilter> open_filters =
      vn::appfw::DocumentFileFlow::openFilters(manager, kType);
    EXPECT_EQ(filterLabels(open_filters), (std::vector<vn::String>{ u8"alpha", u8"beta" }));
    ASSERT_EQ(open_filters.front().extensions.size(), 2u);
    EXPECT_EQ(open_filters.front().extensions[0], vn::String(u8"alpha"));

    const std::vector<vn::appfw::UserIO::FileFilter> named_filters =
      vn::appfw::DocumentFileFlow::openFilters(manager, kType, u8"alpha");
    ASSERT_EQ(named_filters.size(), 1u);
    EXPECT_EQ(named_filters.front().label, vn::String(u8"alpha"));
    ASSERT_EQ(named_filters.front().extensions.size(), 2u);
    EXPECT_EQ(vn::appfw::DocumentFileFlow::openFilters(manager, kType, u8"read_no_ext").size(), 0u);
    EXPECT_EQ(vn::appfw::DocumentFileFlow::openFilters(manager, kType, u8"only_write").size(), 0u);
    EXPECT_EQ(vn::appfw::DocumentFileFlow::openFilters(manager, kType, u8"absent").size(), 0u);

    const std::vector<vn::appfw::UserIO::FileFilter> save_filters =
      vn::appfw::DocumentFileFlow::saveFilters(manager, kType, {});
    EXPECT_EQ(filterLabels(save_filters), (std::vector<vn::String>{ u8"only_write", u8"alpha", u8"beta" }));

    // The recorded format leads when it is one of the offered formats.
    const std::vector<vn::appfw::UserIO::FileFilter> recorded_first =
      vn::appfw::DocumentFileFlow::saveFilters(manager, kType, u8"beta");
    EXPECT_EQ(filterLabels(recorded_first), (std::vector<vn::String>{ u8"beta", u8"only_write", u8"alpha" }));

    // A recorded format that is not a candidate (read-only or suffix-less) changes nothing.
    EXPECT_EQ(filterLabels(vn::appfw::DocumentFileFlow::saveFilters(manager, kType, u8"read_no_ext")),
              filterLabels(save_filters));

    EXPECT_EQ(vn::appfw::DocumentFileFlow::readableSuffixText(manager, kType), vn::String(u8".alpha, .a, .b"));
    EXPECT_EQ(vn::appfw::DocumentFileFlow::writableSuffixText(manager, kType), vn::String(u8".w, .alpha, .a, .b"));

    // An unregistered type has no file flow at all.
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::openFilters(manager, u8"absent").empty());
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::saveFilters(manager, u8"absent", {}).empty());
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::readableSuffixText(manager, u8"absent").empty());
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::writableSuffixText(manager, u8"absent").empty());
}

TEST(DocumentFileFlowTest, GlobalFiltersAndReaderFollowEveryType)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerFlowType(manager, u8"flow_first"));
    ASSERT_TRUE(registerFlowType(manager, u8"flow_second"));

    // Types are walked by id (first, then second) and each type's formats in registration order.
    ASSERT_TRUE(registerFlowFormat(manager, u8"flow_second", u8"b_read", { vn::String(u8"br") }, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, u8"flow_first", u8"a_first", { vn::String(u8"af"), vn::String(u8"af2") }, true, true));
    ASSERT_TRUE(registerFlowFormat(manager, u8"flow_first", u8"a_suffixless", {}, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, u8"flow_first", u8"a_write_only", { vn::String(u8"aw") }, false, true));
    ASSERT_TRUE(registerFlowFormat(manager, u8"flow_second", u8"b_second", { vn::String(u8"bs") }, true, false));

    // The file-first picker list: every readable format with a file suffix, across the types.
    const std::vector<vn::appfw::UserIO::FileFilter> filters = vn::appfw::DocumentFileFlow::openFilters(manager);
    EXPECT_EQ(filterLabels(filters), (std::vector<vn::String>{ u8"a_first", u8"b_read", u8"b_second" }));
    ASSERT_EQ(filters.front().extensions.size(), 2u);

    // The app-wide suffix resolver names the format AND its type; the type-scoped one still guards by type.
    const std::optional<vn::appfw::DocumentFormatReader> reader = vn::appfw::DocumentFileFlow::readerForSource(
      manager, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.BR")));
    ASSERT_TRUE(reader.has_value());
    EXPECT_EQ(reader->type_id, vn::String(u8"flow_second"));
    EXPECT_EQ(reader->name, vn::String(u8"b_read"));
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.aw")))
                   .has_value())
      << "a write-only format is no reader";
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube")))
                   .has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.xyz")))
                   .has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, vn::appfw::DocumentSource{ u8"ftp", u8"server/cube.br" })
                   .has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(manager, {}).has_value());

    EXPECT_EQ(vn::appfw::DocumentFileFlow::readableSuffixText(manager), vn::String(u8".af, .af2, .br, .bs"));
}

TEST(DocumentFileFlowTest, ReaderForOpenPrefersANamedFormatAndOtherwiseReadsTheFileSuffix)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerFlowType(manager, u8"open_first"));
    ASSERT_TRUE(registerFlowType(manager, u8"open_second"));
    ASSERT_TRUE(registerFlowFormat(manager, u8"open_first", u8"afmt", { vn::String(u8"af") }, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, u8"open_second", u8"bfmt", { vn::String(u8"bf") }, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, u8"open_second", u8"memfmt", {}, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, u8"open_second", u8"write_only", {}, false, true));

    const vn::appfw::DocumentSource file = vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.BF"));

    // No type, no format: the app-wide suffix resolves the format and its type.
    const std::optional<vn::appfw::DocumentFormatReader> global =
      vn::appfw::DocumentFileFlow::readerForOpen(manager, file, {}, {});
    ASSERT_TRUE(global.has_value());
    EXPECT_EQ(global->type_id, vn::String(u8"open_second"));
    EXPECT_EQ(global->name, vn::String(u8"bfmt"));

    // A named type scopes the suffix to that type: another type's suffix does not resolve.
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, u8"open_first", {}).has_value());
    EXPECT_EQ(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, u8"open_second", {})->name, vn::String(u8"bfmt"));

    // A named format selects the codec by name: the suffix is not read and any scheme is the format's `read` to
    // judge. It wins over a suffix another format claims too.
    const std::optional<vn::appfw::DocumentFormatReader> memory = vn::appfw::DocumentFileFlow::readerForOpen(
      manager, vn::appfw::DocumentSource{ u8"mem", u8"0x1234" }, u8"open_second", u8"memfmt");
    ASSERT_TRUE(memory.has_value());
    EXPECT_EQ(memory->name, vn::String(u8"memfmt"));
    EXPECT_EQ(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, u8"open_first", u8"afmt")->name,
              vn::String(u8"afmt"));

    // A format name is unique within its type: no type, no resolution. An unknown or non-readable format does NOT
    // fall back to the suffix - the recorded format is how the document was opened.
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, {}, u8"bfmt").has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, u8"open_second", u8"absent").has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForOpen(manager, file, u8"open_second", u8"write_only").has_value());

    // No format and no type: a non-file source has no file suffix to resolve.
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForOpen(manager, vn::appfw::DocumentSource{ u8"mem", u8"0x1" }, {}, {})
                   .has_value());
}

TEST(DocumentFileFlowTest, SourceAndPathResolutionUseTheFileSuffix)
{
    vn::appfw::DocumentManager manager;
    constexpr char8_t         kType[] = u8"file_flow_resolve";
    ASSERT_TRUE(registerFlowType(manager, kType));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"alpha", { vn::String(u8"alpha") }, true, true));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"readonly", { vn::String(u8"ro") }, true, false));
    ASSERT_TRUE(registerFlowFormat(manager, kType, u8"only_write", { vn::String(u8"w") }, false, true));

    EXPECT_EQ(vn::appfw::DocumentFileFlow::suffixOf(std::filesystem::path(u8"/tmp/cube.alpha")), vn::String(u8".alpha"));
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::suffixOf(std::filesystem::path(u8"/tmp/cube")).empty());
    EXPECT_TRUE(vn::appfw::DocumentFileFlow::suffixOf(std::filesystem::path(u8"/tmp/cube.")).empty());

    // A file source's suffix resolves to the readable format (ASCII case-insensitive, leading dot accepted).
    const std::optional<vn::appfw::DocumentFormatReader> reader = vn::appfw::DocumentFileFlow::readerForSource(
      manager, kType, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.ALPHA")));
    ASSERT_TRUE(reader.has_value());
    EXPECT_EQ(reader->name, vn::String(u8"alpha"));

    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, kType, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.w")))
                   .has_value())
      << "a write-only format is no reader";
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, kType, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube")))
                   .has_value())
      << "a path with no suffix resolves to no format";
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, kType, vn::appfw::fileSource(std::filesystem::path(u8"/tmp/cube.xyz")))
                   .has_value())
      << "an unknown suffix resolves to no format";
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(
                   manager, kType, vn::appfw::DocumentSource{ u8"ftp", u8"server/cube.alpha" })
                   .has_value())
      << "a non-file scheme is not this flow's";
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::readerForSource(manager, kType, {}).has_value());

    const std::optional<vn::appfw::DocumentFormatInfo> written =
      vn::appfw::DocumentFileFlow::writableFormatForPath(manager, kType, std::filesystem::path(u8"/tmp/cube.W"));
    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(written->name, vn::String(u8"only_write"));
    ASSERT_TRUE(vn::appfw::DocumentFileFlow::writableFormatForPath(manager, kType, std::filesystem::path(u8"/tmp/cube.alpha"))
                  .has_value());
    EXPECT_FALSE(vn::appfw::DocumentFileFlow::writableFormatForPath(manager, kType, std::filesystem::path(u8"/tmp/cube.ro"))
                   .has_value())
      << "a read-only format is no save destination";
    EXPECT_FALSE(
      vn::appfw::DocumentFileFlow::writableFormatForPath(manager, kType, std::filesystem::path(u8"/tmp/cube")).has_value());
    EXPECT_FALSE(
      vn::appfw::DocumentFileFlow::writableFormatForPath(manager, kType, std::filesystem::path(u8"/tmp/cube.xyz")).has_value());
}

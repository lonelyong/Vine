// DocumentFormatTest.cpp
//
// The document-format registry (appfw-document-model.md 2.12, F10): a format is a registered codec of a document type.
// What the cases pin:
//   1. registration rules: name / suffix grammar, duplicate refusal, at least one callback, a write needs a content
//      callback, types_changed fires on a successful registration;
//   2. derived facts: DocumentTypeInfo.can_open / can_save / save_extensions follow the formats;
//   3. open through a format: source + format are recorded before `opened`, failures answer null, current is untouched;
//   4. save / save-as through a format: content callback + write + markSaved only on success; failure changes nothing.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>

namespace
{

/// The payload a test type's opener accepts, its content callback returns and its format receives.
struct FormatPayload final : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String title;
    int        value = 0;
};

VN_OBJECT_META_IMPL(FormatPayload, vn::Object)

/// A content document that counts nothing: its dirty flag is the one markSaved() clears.
class FormatDocument final : public vn::appfw::ContentDocument {
  public:
    FormatDocument(vn::String type_id, vn::String title)
      : type_id_(std::move(type_id))
      , title_(std::move(title))
    {}

    vn::String typeId() const override
    {
        return type_id_;
    }

    vn::String title() const override
    {
        return title_;
    }

    /// Makes the type's content callback answer null (the "no payload to write" refusal).
    bool refuse_content = false;
    /// What source() and format() held when the manager's save hook ran.
    vn::appfw::DocumentSource saved_source;
    vn::String                saved_format;

  protected:
    void markSaved() override
    {
        saved_source = source();
        saved_format = format();
        vn::appfw::ContentDocument::markSaved();
    }

  private:
    vn::String type_id_;
    vn::String title_;
};

/// A readable + writable format lambda set that records its reads and writes.
struct FormatCalls {
    int                         reads                 = 0;
    int                         writes                = 0;
    bool                        fail_read             = false;
    bool                        fail_write            = false;
    vn::String                  last_written_title;
    vn::appfw::DocumentSource   last_written_source;
};

} // namespace

TEST(DocumentFormatTest, FormatRegistrationRules)
{
    vn::appfw::DocumentManager        manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"fmt";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    // A type without a content callback: a `write` format of it is refused below.
    vn::appfw::DocumentTypeRegistration no_content;
    no_content.type_id = u8"no_content";
    ASSERT_TRUE(manager.registerType(no_content));

    // A second content-bearing type: a suffix its format claims is owned manager-wide (checked below).
    vn::appfw::DocumentTypeRegistration other;
    other.type_id = u8"fmt_other";
    other.content = type.content;
    ASSERT_TRUE(manager.registerType(other));

    int changes = 0;
    manager.types_changed.connect([&changes](vn::appfw::DocumentManager&, vn::EventArgs&) { ++changes; }).detach();

    FormatCalls calls;
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = u8"fmt";
    format.name       = u8"alpha";
    format.extensions = { vn::String(u8"alp"), vn::String(u8"al2") };
    format.read       = [&calls](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        ++calls.reads;
        return std::make_unique<FormatPayload>();
    };
    format.write = [&calls](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++calls.writes;
        return true;
    };
    ASSERT_TRUE(manager.registerFormat(format));
    EXPECT_EQ(changes, 1);

    const std::vector<vn::appfw::DocumentFormatInfo> formats = manager.formats(u8"fmt");
    ASSERT_EQ(formats.size(), 1u);
    EXPECT_EQ(formats[0].name, vn::String(u8"alpha"));
    EXPECT_EQ(formats[0].type_id, vn::String(u8"fmt"));
    EXPECT_TRUE(formats[0].can_read);
    EXPECT_TRUE(formats[0].can_write);
    ASSERT_EQ(formats[0].extensions.size(), 2u);

    // Lookup by name and by suffix (case-insensitive, one leading dot accepted).
    ASSERT_TRUE(manager.findFormat(u8"fmt", u8"alpha").has_value());
    EXPECT_FALSE(manager.findFormat(u8"fmt", u8"absent").has_value());
    EXPECT_FALSE(manager.findFormat(u8"absent", u8"alpha").has_value());
    ASSERT_TRUE(manager.formatForExtension(u8"fmt", u8"alp").has_value());
    ASSERT_TRUE(manager.formatForExtension(u8"fmt", u8"ALP").has_value());
    ASSERT_TRUE(manager.formatForExtension(u8"fmt", u8".al2").has_value());
    EXPECT_EQ(manager.formatForExtension(u8"fmt", u8"alp")->name, vn::String(u8"alpha"));
    EXPECT_FALSE(manager.formatForExtension(u8"fmt", u8"other").has_value());
    EXPECT_FALSE(manager.formatForExtension(u8"fmt", vn::String()).has_value());

    // Refusals: nothing is registered and nothing fires.
    auto refuse = [&manager](vn::appfw::DocumentFormatRegistration candidate) {
        return manager.registerFormat(candidate);
    };
    {
        vn::appfw::DocumentFormatRegistration unknown_type = format;
        unknown_type.type_id                               = u8"absent";
        EXPECT_FALSE(refuse(unknown_type));
    }
    {
        vn::appfw::DocumentFormatRegistration empty_type = format;
        empty_type.type_id                               = vn::String();
        EXPECT_FALSE(refuse(empty_type));
    }
    {
        vn::appfw::DocumentFormatRegistration empty_name = format;
        empty_name.name                                  = vn::String();
        EXPECT_FALSE(refuse(empty_name));
    }
    {
        vn::appfw::DocumentFormatRegistration duplicate_name = format;
        duplicate_name.extensions                            = { vn::String(u8"dup") };
        EXPECT_FALSE(refuse(duplicate_name)) << "a second format under a taken name is refused";
    }
    for (const char8_t* bad_suffix : { u8"", u8"a.b", u8"a b", u8"a/b", u8"a\\b", u8"a:b" }) {
        vn::appfw::DocumentFormatRegistration bad = format;
        bad.name                                  = u8"bad";
        bad.extensions                            = { vn::String(bad_suffix) };
        EXPECT_FALSE(refuse(bad)) << "suffix '" << reinterpret_cast<const char*>(bad_suffix) << "' must be refused";
    }
    {
        vn::appfw::DocumentFormatRegistration repeated = format;
        repeated.name                                  = u8"repeated";
        repeated.extensions                            = { vn::String(u8"same"), vn::String(u8"SAME") };
        EXPECT_FALSE(refuse(repeated)) << "a suffix repeated within one registration is refused";
    }
    {
        vn::appfw::DocumentFormatRegistration duplicate_suffix = format;
        duplicate_suffix.name                                  = u8"beta";
        duplicate_suffix.extensions                            = { vn::String(u8"alp") };
        EXPECT_FALSE(refuse(duplicate_suffix)) << "a suffix another format already claims is refused";
    }
    {
        // A suffix another TYPE claims is refused too: one file suffix names one format in the manager, which is what
        // lets the file-first open flow resolve a picked file without naming a type.
        vn::appfw::DocumentFormatRegistration cross_type = format;
        cross_type.type_id                               = u8"fmt_other";
        cross_type.name                                  = u8"cross";
        cross_type.extensions                            = { vn::String(u8"alp") };
        EXPECT_FALSE(refuse(cross_type)) << "a suffix another type claims is refused";
        EXPECT_TRUE(manager.formats(u8"fmt_other").empty());
    }
    {
        vn::appfw::DocumentFormatRegistration no_callback;
        no_callback.type_id = u8"fmt";
        no_callback.name    = u8"empty";
        EXPECT_FALSE(refuse(no_callback));
    }
    {
        vn::appfw::DocumentFormatRegistration writable;
        writable.type_id    = u8"no_content";
        writable.name       = u8"w";
        writable.extensions = { vn::String(u8"w") };
        writable.write      = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
        EXPECT_FALSE(refuse(writable)) << "a write needs the type's content callback";
    }
    EXPECT_EQ(changes, 1) << "a refused registration fires nothing";
    EXPECT_EQ(manager.formats(u8"fmt").size(), 1u);
}

TEST(DocumentFormatTest, SaveFactsFollowTheFormats)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"facts";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    const std::optional<vn::appfw::DocumentTypeInfo> empty = manager.typeInfo(u8"facts");
    ASSERT_TRUE(empty.has_value());
    EXPECT_FALSE(empty->can_open);
    EXPECT_FALSE(empty->can_save);
    EXPECT_TRUE(empty->save_extensions.empty());

    // A readable-only format opens: can_open is true, save facts stay empty.
    vn::appfw::DocumentFormatRegistration readable;
    readable.type_id    = u8"facts";
    readable.name       = u8"r";
    readable.extensions = { vn::String(u8"r") };
    readable.read       = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerFormat(readable));
    std::optional<vn::appfw::DocumentTypeInfo> info = manager.typeInfo(u8"facts");
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->can_open);
    EXPECT_FALSE(info->can_save);
    EXPECT_TRUE(info->save_extensions.empty());

    // Writable formats contribute the save capability and their suffix hints, in registration order.
    vn::appfw::DocumentFormatRegistration w1;
    w1.type_id    = u8"facts";
    w1.name       = u8"w1";
    w1.extensions = { vn::String(u8"w1"), vn::String(u8"w1b") };
    w1.write      = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    ASSERT_TRUE(manager.registerFormat(w1));

    // A suffix-less writable format: can_save stays true, the hint list gains nothing.
    vn::appfw::DocumentFormatRegistration suffix_less;
    suffix_less.type_id = u8"facts";
    suffix_less.name    = u8"mem";
    suffix_less.write   = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    ASSERT_TRUE(manager.registerFormat(suffix_less));

    vn::appfw::DocumentFormatRegistration w2;
    w2.type_id    = u8"facts";
    w2.name       = u8"w2";
    w2.extensions = { vn::String(u8"w2") };
    w2.write      = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    ASSERT_TRUE(manager.registerFormat(w2));

    info = manager.typeInfo(u8"facts");
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->can_open);
    EXPECT_TRUE(info->can_save);
    ASSERT_EQ(info->save_extensions.size(), 3u);
    EXPECT_EQ(info->save_extensions[0], vn::String(u8"w1"));
    EXPECT_EQ(info->save_extensions[1], vn::String(u8"w1b"));
    EXPECT_EQ(info->save_extensions[2], vn::String(u8"w2"));

    // The listing carries the same derived facts.
    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    EXPECT_TRUE(types[0].can_open);
    EXPECT_TRUE(types[0].can_save);
    EXPECT_EQ(types[0].save_extensions.size(), 3u);
}

TEST(DocumentFormatTest, CanOpenFollowsTheReadableFormats)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"canopen";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));
    EXPECT_FALSE(manager.typeInfo(u8"canopen")->can_open);

    // A write-only format is not an open door.
    vn::appfw::DocumentFormatRegistration write_only;
    write_only.type_id = u8"canopen";
    write_only.name    = u8"w";
    write_only.write   = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    ASSERT_TRUE(manager.registerFormat(write_only));
    EXPECT_FALSE(manager.typeInfo(u8"canopen")->can_open);
    EXPECT_FALSE(manager.readerForFormat(u8"canopen", u8"w").has_value());
    EXPECT_FALSE(manager.readerForExtension(u8"canopen", u8"w").has_value());

    // A readable format turns can_open true and answers the reader lookups.
    vn::appfw::DocumentFormatRegistration readable;
    readable.type_id    = u8"canopen";
    readable.name       = u8"r";
    readable.extensions = { vn::String(u8"r") };
    readable.read       = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerFormat(readable));
    EXPECT_TRUE(manager.typeInfo(u8"canopen")->can_open);
    ASSERT_TRUE(manager.readerForFormat(u8"canopen", u8"r").has_value());
    ASSERT_TRUE(manager.readerForExtension(u8"canopen", u8"r").has_value());
    EXPECT_EQ(manager.readerForExtension(u8"canopen", u8"R")->name, vn::String(u8"r"));
    EXPECT_FALSE(manager.readerForFormat(u8"canopen", u8"absent").has_value());
    EXPECT_FALSE(manager.readerForExtension(u8"canopen", u8"absent").has_value());
}

TEST(DocumentFormatTest, OpeningAFormatRecordsItsSourceAndFormat)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"openable";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));
    ASSERT_TRUE(manager.registerOpener<FormatPayload>({
      .type_id = u8"openable",
      .open    = [](const FormatPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<FormatDocument>(u8"openable", payload.title);
      },
    }));

    // The readable codec value: it carries the format name and runs on the caller's thread.
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = u8"openable";
    format.name       = u8"f";
    format.extensions = { vn::String(u8"f") };
    format.read       = [](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        auto payload  = std::make_unique<FormatPayload>();
        payload->title = source.address;
        return payload;
    };
    ASSERT_TRUE(manager.registerFormat(format));

    // A read that answers null, an unknown format and a payload with no opener each answer null.
    vn::appfw::DocumentFormatRegistration failing;
    failing.type_id    = u8"openable";
    failing.name       = u8"failing";
    failing.extensions = { vn::String(u8"x") };
    failing.read       = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return nullptr;
    };
    ASSERT_TRUE(manager.registerFormat(failing));

    const std::optional<vn::appfw::DocumentFormatReader> reader = manager.readerForFormat(u8"openable", u8"f");
    ASSERT_TRUE(reader.has_value());

    const vn::appfw::DocumentSource source{ u8"file", u8"/tmp/cube.f" };
    EXPECT_EQ(manager.openFormat(u8"openable", u8"failing", source), nullptr);
    EXPECT_EQ(manager.openFormat(u8"openable", u8"absent", source), nullptr);
    EXPECT_EQ(manager.openFormat(u8"openable", u8"f", {}), nullptr) << "an invalid source is refused before the read";
    EXPECT_EQ(manager.openFormatPayload(*reader, {}, std::make_unique<FormatPayload>()), nullptr)
      << "the payload install half refuses an invalid source too";
    EXPECT_EQ(manager.openFormatPayload(*reader, source, nullptr), nullptr);
    {
        vn::appfw::DocumentFormatReader unknown;
        unknown.type_id = u8"openable";
        unknown.name    = u8"absent";
        EXPECT_EQ(manager.openFormatPayload(unknown, source, std::make_unique<FormatPayload>()), nullptr)
          << "a reader naming no registered readable format is refused";
    }
    EXPECT_EQ(manager.current(), nullptr) << "openFormat never selects the document";

    vn::appfw::DocumentSource observed_source;
    vn::String               observed_format;
    int                      opened = 0;
    manager.opened.connect([&](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs& args) {
        ++opened;
        observed_source = args.document()->source();
        observed_format = args.document()->format();
    }).detach();

    vn::appfw::Document* document = manager.openFormat(u8"openable", u8"f", source);
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(opened, 1);
    EXPECT_TRUE(observed_source == source) << "the source is recorded before `opened` fires";
    EXPECT_EQ(observed_format, vn::String(u8"f")) << "the format is recorded before `opened` fires";
    EXPECT_TRUE(document->source() == source);
    EXPECT_EQ(document->format(), vn::String(u8"f"));
    EXPECT_EQ(document->title(), vn::String(u8"/tmp/cube.f"));
    EXPECT_EQ(manager.current(), nullptr) << "opening through a format leaves current() alone";

    // openFormatPayload is the application-thread install half of a worker read.
    auto payload  = std::make_unique<FormatPayload>();
    payload->title = u8"from a payload";
    vn::appfw::Document* installed =
      manager.openFormatPayload(*reader, vn::appfw::DocumentSource{ u8"file", u8"/tmp/other.f" }, std::move(payload));
    ASSERT_NE(installed, nullptr);
    EXPECT_EQ(installed->title(), vn::String(u8"from a payload"));
    EXPECT_EQ(installed->format(), vn::String(u8"f"));
    EXPECT_EQ(opened, 2);
}

TEST(DocumentFormatTest, SavingThroughAFormatRecordsAndCleans)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"saveable";
    type.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<FormatDocument>(u8"saveable", u8"doc"); };
    type.content = [](const vn::appfw::Document& document) -> std::unique_ptr<vn::Object> {
        const auto* format_document = dynamic_cast<const FormatDocument*>(&document);
        if (format_document == nullptr || format_document->refuse_content) {
            return nullptr;
        }
        auto payload   = std::make_unique<FormatPayload>();
        payload->title = document.title();
        return payload;
    };
    ASSERT_TRUE(manager.registerType(type));

    FormatCalls calls;
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = u8"saveable";
    format.name       = u8"w";
    format.extensions = { vn::String(u8"w") };
    format.write      = [&calls](const vn::Object& content, const vn::appfw::DocumentSource& source) {
        ++calls.writes;
        if (calls.fail_write) {
            return false;
        }
        const auto* payload = vn::obj_cast<FormatPayload>(&content);
        calls.last_written_title  = payload != nullptr ? payload->title : vn::String();
        calls.last_written_source = source;
        return true;
    };
    ASSERT_TRUE(manager.registerFormat(format));

    auto* document = dynamic_cast<FormatDocument*>(manager.create(u8"saveable"));
    ASSERT_NE(document, nullptr);
    document->commitChange();
    EXPECT_TRUE(document->isDirty());

    // Neither a format nor a source: cannot save in place.
    EXPECT_FALSE(manager.canSave(*document));
    EXPECT_FALSE(manager.save(*document));
    EXPECT_EQ(calls.writes, 0);

    // A successful save-as writes the content payload, records source + format and marks the document saved.
    const vn::appfw::DocumentSource file{ u8"file", u8"/tmp/doc.w" };
    ASSERT_TRUE(manager.saveAs(*document, file, u8"w"));
    EXPECT_EQ(calls.writes, 1);
    EXPECT_TRUE(calls.last_written_source == file);
    EXPECT_EQ(calls.last_written_title, vn::String(u8"doc"));
    EXPECT_TRUE(document->source() == file);
    EXPECT_EQ(document->format(), vn::String(u8"w"));
    EXPECT_TRUE(document->saved_source == file) << "save-as records the new source before markSaved() runs";
    EXPECT_EQ(document->saved_format, vn::String(u8"w")) << "save-as records the new format before markSaved() runs";
    EXPECT_FALSE(document->isDirty()) << "markSaved() runs after a successful write";

    // Now canSave() answers true and save() writes back through the recorded format and source.
    EXPECT_TRUE(manager.canSave(*document));
    document->commitChange();
    ASSERT_TRUE(document->isDirty());
    EXPECT_TRUE(manager.save(*document));
    EXPECT_EQ(calls.writes, 2);
    EXPECT_TRUE(calls.last_written_source == file);
    EXPECT_FALSE(document->isDirty());

    // A refused write changes nothing: the document stays dirty with its source and format.
    calls.fail_write = true;
    document->commitChange();
    ASSERT_TRUE(document->isDirty());
    EXPECT_FALSE(manager.save(*document));
    EXPECT_TRUE(document->isDirty()) << "a failed save must not mark the document saved";
    EXPECT_TRUE(document->source() == file);
    EXPECT_EQ(document->format(), vn::String(u8"w"));
    EXPECT_FALSE(manager.saveAs(*document, { u8"file", u8"/tmp/other.w" }, u8"w"));
    EXPECT_TRUE(document->source() == file) << "a refused save-as records nothing";
    calls.fail_write = false;

    // A content callback that returns null refuses before any write.
    document->refuse_content = true;
    const int writes_before  = calls.writes;
    EXPECT_FALSE(manager.save(*document));
    EXPECT_EQ(calls.writes, writes_before);
    document->refuse_content = false;

    // An invalid source and an unknown format are refused.
    EXPECT_FALSE(manager.saveAs(*document, {}, u8"w"));
    EXPECT_FALSE(manager.saveAs(*document, file, u8"absent"));
    EXPECT_TRUE(document->source() == file);
}

TEST(DocumentFormatTest, RegisteringAFormatDuringASaveKeepsTheSavingFormat)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"reentrant";
    type.create  = [](const vn::appfw::CommandArguments&) {
        return std::make_unique<FormatDocument>(u8"reentrant", u8"doc");
    };

    int registered_during_content = 0;
    type.content = [&manager, &registered_during_content](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        if (registered_during_content < 2) {
            const char8_t* const extra_names[] = { u8"extra_one", u8"extra_two" };
            const char8_t* const extra_name    = extra_names[registered_during_content];
            ++registered_during_content;
            vn::appfw::DocumentFormatRegistration extra;
            extra.type_id    = u8"reentrant";
            extra.name       = extra_name;
            extra.extensions = { vn::String(extra_name) };
            extra.write      = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
            EXPECT_TRUE(manager.registerFormat(extra));
        }
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    FormatCalls calls;
    vn::appfw::DocumentFormatRegistration first;
    first.type_id    = u8"reentrant";
    first.name       = u8"first";
    first.extensions = { vn::String(u8"first") };
    first.write      = [&calls](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++calls.writes;
        return true;
    };
    ASSERT_TRUE(manager.registerFormat(first));

    auto* document = dynamic_cast<FormatDocument*>(manager.create(u8"reentrant"));
    ASSERT_NE(document, nullptr);

    // The content callback registers another format of the same type while save-as is already writing through
    // `first`: the format list reallocates, and the save must still use and record `first`.
    const vn::appfw::DocumentSource file{ u8"file", u8"/tmp/reentrant.first" };
    ASSERT_TRUE(manager.saveAs(*document, file, u8"first"));
    EXPECT_EQ(registered_during_content, 1);
    EXPECT_EQ(calls.writes, 1);
    EXPECT_EQ(document->format(), vn::String(u8"first"));
    EXPECT_TRUE(document->source() == file);
    EXPECT_FALSE(document->isDirty());

    // save() has the same rule: its content callback also registers a format, and the recorded format still wins.
    document->commitChange();
    ASSERT_TRUE(manager.save(*document));
    EXPECT_EQ(registered_during_content, 2);
    EXPECT_EQ(calls.writes, 2);
    EXPECT_EQ(document->format(), vn::String(u8"first"));
    EXPECT_FALSE(document->isDirty());
    EXPECT_EQ(manager.formats(u8"reentrant").size(), 3u);
}

TEST(DocumentFormatTest, FileSuffixLookupsSearchEveryType)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration alpha;
    alpha.type_id = u8"alpha_type";
    alpha.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(alpha));
    vn::appfw::DocumentTypeRegistration beta;
    beta.type_id = u8"beta_type";
    ASSERT_TRUE(manager.registerType(beta));

    const auto readable = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };

    vn::appfw::DocumentFormatRegistration alpha_format;
    alpha_format.type_id    = u8"alpha_type";
    alpha_format.name       = u8"afmt";
    alpha_format.extensions = { vn::String(u8"aext") };
    alpha_format.read       = readable;
    ASSERT_TRUE(manager.registerFormat(alpha_format));

    vn::appfw::DocumentFormatRegistration beta_readable;
    beta_readable.type_id    = u8"beta_type";
    beta_readable.name       = u8"bfmt";
    beta_readable.extensions = { vn::String(u8"bext") };
    beta_readable.read       = readable;
    ASSERT_TRUE(manager.registerFormat(beta_readable));

    // A suffix-less format: reached by its name, absent from the suffix table.
    vn::appfw::DocumentFormatRegistration beta_memory;
    beta_memory.type_id = u8"beta_type";
    beta_memory.name    = u8"memory";
    beta_memory.read    = readable;
    ASSERT_TRUE(manager.registerFormat(beta_memory));

    // A write-only format claims its suffix, so the suffix lookup finds it and the reader lookup refuses.
    vn::appfw::DocumentFormatRegistration alpha_write_only;
    alpha_write_only.type_id    = u8"alpha_type";
    alpha_write_only.name       = u8"wonly";
    alpha_write_only.extensions = { vn::String(u8"wext") };
    alpha_write_only.write      = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    ASSERT_TRUE(manager.registerFormat(alpha_write_only));

    // The app-wide suffix lookup: case-insensitive, a leading dot accepted, and it names the owning type.
    const std::optional<vn::appfw::DocumentFormatInfo> alpha_hit = manager.formatForExtension(u8".AEXT");
    ASSERT_TRUE(alpha_hit.has_value());
    EXPECT_EQ(alpha_hit->type_id, vn::String(u8"alpha_type"));
    EXPECT_EQ(alpha_hit->name, vn::String(u8"afmt"));
    const std::optional<vn::appfw::DocumentFormatInfo> beta_hit = manager.formatForExtension(u8"bext");
    ASSERT_TRUE(beta_hit.has_value());
    EXPECT_EQ(beta_hit->type_id, vn::String(u8"beta_type"));
    EXPECT_FALSE(manager.formatForExtension(u8"absent").has_value());
    EXPECT_FALSE(manager.formatForExtension(vn::String()).has_value());
    EXPECT_FALSE(manager.formatForExtension(u8"memory").has_value()) << "a suffix-less format is not in the suffix table";

    // The app-wide reader lookup: nullopt for a write-only claim or an unknown suffix.
    const std::optional<vn::appfw::DocumentFormatReader> reader = manager.readerForExtension(u8"BEXT");
    ASSERT_TRUE(reader.has_value());
    EXPECT_EQ(reader->type_id, vn::String(u8"beta_type"));
    EXPECT_EQ(reader->name, vn::String(u8"bfmt"));
    EXPECT_TRUE(reader->read != nullptr);
    EXPECT_FALSE(manager.readerForExtension(u8"wext").has_value()) << "the claiming format is write-only";
    EXPECT_FALSE(manager.readerForExtension(u8"absent").has_value());
    EXPECT_FALSE(manager.readerForExtension(u8"memory").has_value());
    ASSERT_TRUE(manager.readerForFormat(u8"beta_type", u8"memory").has_value()) << "reached by its name instead";

    // A suffix another type claims is refused, leaving the first owner in place.
    vn::appfw::DocumentFormatRegistration conflicting;
    conflicting.type_id    = u8"beta_type";
    conflicting.name       = u8"conflict";
    conflicting.extensions = { vn::String(u8"aext") };
    conflicting.read       = readable;
    EXPECT_FALSE(manager.registerFormat(conflicting));
    ASSERT_TRUE(manager.formatForExtension(u8"aext").has_value());
    EXPECT_EQ(manager.formatForExtension(u8"aext")->type_id, vn::String(u8"alpha_type"));
}

TEST(DocumentFormatTest, ReadParametersMustBeWellFormedAndReadDefaultsNeedParameters)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"read_parameters";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    const auto read = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&,
                         vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };

    vn::appfw::CommandParameter value;
    value.name          = u8"value";
    value.kind          = vn::appfw::CommandParameterKind::Double;
    value.default_value = vn::appfw::CommandValue(1.0);
    value.constraint    = vn::appfw::CommandNumberInterval{ vn::appfw::CommandNumberBound{ 0.0, true }, std::nullopt };

    vn::appfw::DocumentFormatRegistration format;
    format.type_id         = u8"read_parameters";
    format.name            = u8"params";
    format.read            = read;
    format.read_parameters.parameters = { value };

    // Defaults need a declaration, and a declaration needs a read callback.
    {
        vn::appfw::DocumentFormatRegistration defaults_without_declaration = format;
        defaults_without_declaration.read_parameters = {};
        defaults_without_declaration.read_defaults   = [] { return vn::appfw::CommandArguments{}; };
        EXPECT_FALSE(manager.registerFormat(defaults_without_declaration));
    }
    {
        vn::appfw::DocumentFormatRegistration write_only;
        write_only.type_id         = u8"read_parameters";
        write_only.name            = u8"write_only_params";
        write_only.read_parameters = format.read_parameters;
        write_only.write           = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
        EXPECT_FALSE(manager.registerFormat(write_only));
    }
    {
        vn::appfw::DocumentFormatRegistration malformed = format;
        malformed.name                                  = u8"duplicate_names";
        malformed.read_parameters.parameters.push_back(value);
        EXPECT_FALSE(manager.registerFormat(malformed));
    }
    {
        vn::appfw::DocumentFormatRegistration malformed = format;
        malformed.name                                  = u8"required_default";
        malformed.read_parameters.parameters.front().required = true;
        EXPECT_FALSE(manager.registerFormat(malformed));
    }
    {
        vn::appfw::DocumentFormatRegistration malformed = format;
        malformed.name                                  = u8"out_of_range_default";
        malformed.read_parameters.parameters.front().default_value = vn::appfw::CommandValue(-1.0);
        EXPECT_FALSE(manager.registerFormat(malformed));
    }
    EXPECT_TRUE(manager.formats(u8"read_parameters").empty());

    ASSERT_TRUE(manager.registerFormat(format));
    const std::optional<vn::appfw::DocumentFormatReader> reader = manager.readerForFormat(u8"read_parameters", u8"params");
    ASSERT_TRUE(reader.has_value());
    ASSERT_EQ(reader->read_parameters.parameters.size(), 1u);
    EXPECT_EQ(reader->read_parameters.parameters.front().name, vn::String(u8"value"));
}

TEST(DocumentFormatTest, ReadDefaultsAreValidatedAndOverlayDeclarationDefaults)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"read_defaults";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    const auto read = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&,
                         vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };

    vn::appfw::CommandParameter a;
    a.name          = u8"a";
    a.kind          = vn::appfw::CommandParameterKind::Double;
    a.required      = false;
    a.default_value = vn::appfw::CommandValue(1.0);
    a.constraint    = vn::appfw::CommandNumberInterval{ vn::appfw::CommandNumberBound{ 0.0, false }, vn::appfw::CommandNumberBound{ 10.0, false } };

    vn::appfw::CommandParameter b;
    b.name          = u8"b";
    b.kind          = vn::appfw::CommandParameterKind::Double;
    b.required      = false;
    b.default_value = vn::appfw::CommandValue(2.0);

    vn::appfw::CommandParameter c;
    c.name     = u8"c";
    c.kind     = vn::appfw::CommandParameterKind::String;
    c.required = true;

    vn::appfw::CommandParameterSet declaration;
    declaration.is_default = true;
    declaration.parameters = { a, b };

    vn::appfw::DocumentFormatRegistration format;
    format.type_id         = u8"read_defaults";
    format.name            = u8"defaults";
    format.read            = read;
    format.read_parameters = declaration;
    format.read_defaults   = [] {
        return vn::appfw::CommandArguments::fromValues({
          { vn::String(u8"a"), vn::appfw::CommandValue(3.5) },
        });
    };
    ASSERT_TRUE(manager.registerFormat(format));
    const std::optional<vn::appfw::DocumentFormatReader> reader = manager.readerForFormat(u8"read_defaults", u8"defaults");
    ASSERT_TRUE(reader.has_value());

    const vn::appfw::DocumentReadPreparation prepared = manager.prepareReadParameters(*reader);
    ASSERT_TRUE(prepared.problem.empty()) << prepared.problem.as_std_str();
    ASSERT_EQ(prepared.declaration.parameters.size(), 2u);
    ASSERT_TRUE(prepared.declaration.parameters[0].default_value.has_value());
    EXPECT_EQ(*prepared.declaration.parameters[0].default_value->doubleValue(), 3.5)
      << "the provider overrides the declared default";
    EXPECT_EQ(*prepared.declaration.parameters[1].default_value->doubleValue(), 2.0)
      << "a name the provider omits keeps its static default";

    const vn::appfw::DocumentReadResolution values = manager.resolveReadValues(prepared, {});
    ASSERT_TRUE(values.problem.empty()) << values.problem.as_std_str();
    EXPECT_EQ(values.values.value<double>(u8"a"), 3.5);
    EXPECT_EQ(values.values.value<double>(u8"b"), 2.0);

    // Every invalid provider answer is a preparation problem and leaves the declaration empty.
    const auto expect_provider_refusal = [&](const char8_t* name, std::function<vn::appfw::CommandArguments()> provider,
                                             const char8_t* needle) {
        vn::appfw::DocumentFormatRegistration candidate = format;
        candidate.name                                  = name;
        candidate.read_defaults                         = std::move(provider);
        ASSERT_TRUE(manager.registerFormat(candidate)) << reinterpret_cast<const char*>(name);
        const auto candidate_reader = manager.readerForFormat(u8"read_defaults", vn::String(name));
        ASSERT_TRUE(candidate_reader.has_value());
        const vn::appfw::DocumentReadPreparation bad = manager.prepareReadParameters(*candidate_reader);
        EXPECT_FALSE(bad.problem.empty()) << reinterpret_cast<const char*>(name);
        if (needle != nullptr) {
            EXPECT_NE(bad.problem.find(vn::String(needle)), vn::String::npos)
              << reinterpret_cast<const char*>(name) << ": " << bad.problem.as_std_str();
        }
        EXPECT_TRUE(bad.declaration.parameters.empty()) << reinterpret_cast<const char*>(name);
    };
    expect_provider_refusal(u8"unknown", [] {
        return vn::appfw::CommandArguments::fromValues({ { vn::String(u8"bogus"), vn::appfw::CommandValue(1.0) } });
    }, u8"unknown parameter");
    expect_provider_refusal(u8"wrong_kind", [] {
        return vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(u8"text") } });
    }, u8"parameter --a");
    expect_provider_refusal(u8"out_of_range", [] {
        return vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(20.0) } });
    }, u8"parameter --a");
    expect_provider_refusal(u8"duplicate", [] {
        return vn::appfw::CommandArguments::fromValues({
          { vn::String(u8"a"), vn::appfw::CommandValue(2.0) },
          { vn::String(u8"a"), vn::appfw::CommandValue(3.0) },
        });
    }, u8"duplicate parameter");
    expect_provider_refusal(u8"tokens_only", [] {
        return vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"2.0") });
    }, u8"typed values");
    expect_provider_refusal(u8"tokens_and_values", [] {
        return vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"2.0") },
                                           { { vn::String(u8"a"), vn::appfw::CommandValue(2.0) } }, vn::String{});
    }, u8"typed values");
    expect_provider_refusal(u8"throws", [] () -> vn::appfw::CommandArguments { throw std::runtime_error("boom"); }, u8"failed");

    // A required declaration is not a preparation failure: resolution reports it when still missing.
    vn::appfw::CommandParameterSet required_declaration = declaration;
    required_declaration.parameters.push_back(c);
    vn::appfw::DocumentFormatRegistration required_format;
    required_format.type_id         = u8"read_defaults";
    required_format.name            = u8"required";
    required_format.read            = read;
    required_format.read_parameters = required_declaration;
    ASSERT_TRUE(manager.registerFormat(required_format));
    const auto required_reader = manager.readerForFormat(u8"read_defaults", u8"required");
    ASSERT_TRUE(required_reader.has_value());
    const vn::appfw::DocumentReadPreparation required_prepared = manager.prepareReadParameters(*required_reader);
    EXPECT_TRUE(required_prepared.problem.empty()) << "an omitted required parameter waits for resolution";
    const vn::appfw::DocumentReadResolution required_missing = manager.resolveReadValues(required_prepared, {});
    EXPECT_FALSE(required_missing.problem.empty());
    EXPECT_NE(required_missing.problem.find(vn::String(u8"--c")), vn::String::npos);

    vn::appfw::DocumentFormatRegistration required_with_default = required_format;
    required_with_default.name                                  = u8"required_default";
    required_with_default.read_defaults                         = [] {
        return vn::appfw::CommandArguments::fromValues({ { vn::String(u8"c"), vn::appfw::CommandValue(u8"x") } });
    };
    ASSERT_TRUE(manager.registerFormat(required_with_default));
    const auto bad_required_reader = manager.readerForFormat(u8"read_defaults", u8"required_default");
    ASSERT_TRUE(bad_required_reader.has_value());
    const auto bad_required_prepared = manager.prepareReadParameters(*bad_required_reader);
    EXPECT_FALSE(bad_required_prepared.problem.empty());
    EXPECT_NE(bad_required_prepared.problem.find(vn::String(u8"required read parameter --c")), vn::String::npos);
}

TEST(DocumentFormatTest, ResolveReadValuesFillsDefaultsAndRefusesBadInput)
{
    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"read_resolve";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));

    const auto read = [](const vn::appfw::DocumentSource&, const vn::appfw::CommandArguments&,
                         vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };

    vn::appfw::CommandParameter a;
    a.name          = u8"a";
    a.kind          = vn::appfw::CommandParameterKind::Double;
    a.required      = false;
    a.default_value = vn::appfw::CommandValue(1.0);
    a.constraint    = vn::appfw::CommandNumberInterval{ vn::appfw::CommandNumberBound{ 0.0, false }, vn::appfw::CommandNumberBound{ 10.0, false } };

    vn::appfw::CommandParameter b;
    b.name     = u8"b";
    b.kind     = vn::appfw::CommandParameterKind::Double;
    b.required = false;

    vn::appfw::CommandParameter c;
    c.name     = u8"c";
    c.kind     = vn::appfw::CommandParameterKind::Integer;
    c.required = true;

    vn::appfw::CommandParameterSet declaration;
    declaration.is_default = true;
    declaration.parameters = { a, b, c };

    vn::appfw::DocumentFormatRegistration format;
    format.type_id         = u8"read_resolve";
    format.name            = u8"resolve";
    format.read            = read;
    format.read_parameters = declaration;
    ASSERT_TRUE(manager.registerFormat(format));
    const auto reader = manager.readerForFormat(u8"read_resolve", u8"resolve");
    ASSERT_TRUE(reader.has_value());
    const vn::appfw::DocumentReadPreparation prepared = manager.prepareReadParameters(*reader);
    ASSERT_TRUE(prepared.problem.empty());

    // Token-shaped answer: supplied a, omitted b (no default -> absent), required c supplied.
    const vn::appfw::DocumentReadResolution token_values =
      manager.resolveReadValues(prepared, vn::appfw::CommandArguments(std::vector<vn::String>{
                                            vn::String(u8"--a"), vn::String(u8"2.5"), vn::String(u8"--c"), vn::String(u8"7") }));
    ASSERT_TRUE(token_values.problem.empty()) << token_values.problem.as_std_str();
    EXPECT_EQ(token_values.values.value<double>(u8"a"), 2.5);
    EXPECT_EQ(token_values.values.value<int>(u8"c"), 7);
    EXPECT_FALSE(token_values.values.value<double>(u8"b").has_value()) << "no fabricated value for an absent optional";

    // Typed answer through the same resolver.
    const vn::appfw::DocumentReadResolution typed_values = manager.resolveReadValues(
      prepared, vn::appfw::CommandArguments::fromValues({
                  { vn::String(u8"c"), vn::appfw::CommandValue(7) },
                }));
    ASSERT_TRUE(typed_values.problem.empty()) << typed_values.problem.as_std_str();
    EXPECT_EQ(typed_values.values.value<double>(u8"a"), 1.0) << "declaration default filled";
    EXPECT_EQ(typed_values.values.value<int>(u8"c"), 7);

    const auto expect_refusal = [&](const vn::appfw::CommandArguments& supplied, const char8_t* needle) {
        const vn::appfw::DocumentReadResolution refused = manager.resolveReadValues(prepared, supplied);
        EXPECT_FALSE(refused.problem.empty());
        if (needle != nullptr) {
            EXPECT_NE(refused.problem.find(vn::String(needle)), vn::String::npos) << refused.problem.as_std_str();
        }
        EXPECT_TRUE(refused.values.tokens().empty());
    };
    expect_refusal(vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"99"),
                                                                            vn::String(u8"--c"), vn::String(u8"7") }),
                   u8"parameter --a");
    expect_refusal(vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"2"),
                                                                            vn::String(u8"--a"), vn::String(u8"3"),
                                                                            vn::String(u8"--c"), vn::String(u8"7") }),
                   u8"duplicate");
    expect_refusal(vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--bogus"), vn::String(u8"1") }),
                   u8"unknown parameter");
    expect_refusal(vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"2") }),
                   u8"missing required");
    expect_refusal(vn::appfw::CommandArguments::fromValues({ { vn::String(u8"x"), vn::appfw::CommandValue(1) } }), u8"unknown");

    // A wrong typed constraint also refuses through the same funnel.
    expect_refusal(vn::appfw::CommandArguments::fromValues({
                     { vn::String(u8"a"), vn::appfw::CommandValue(-1.0) },
                     { vn::String(u8"c"), vn::appfw::CommandValue(7) },
                   }),
                   u8"parameter --a");
    // Missing required in a typed call is refused too (this call supplies only c? no: c is supplied above; omit it).
    expect_refusal(vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(2.0) } }),
                   u8"missing required");

    // A format with no declared parameters accepts only an empty carrier.
    vn::appfw::DocumentFormatRegistration plain;
    plain.type_id = u8"read_resolve";
    plain.name    = u8"plain";
    plain.read    = read;
    ASSERT_TRUE(manager.registerFormat(plain));
    const auto plain_reader = manager.readerForFormat(u8"read_resolve", u8"plain");
    ASSERT_TRUE(plain_reader.has_value());
    const vn::appfw::DocumentReadPreparation plain_prepared = manager.prepareReadParameters(*plain_reader);
    EXPECT_TRUE(plain_prepared.problem.empty());
    EXPECT_TRUE(plain_prepared.declaration.parameters.empty());
    const vn::appfw::DocumentReadResolution plain_values = manager.resolveReadValues(plain_prepared, {});
    EXPECT_TRUE(plain_values.problem.empty());
    EXPECT_TRUE(plain_values.values.tokens().empty());
    EXPECT_TRUE(plain_values.values.values().empty());
    const vn::appfw::DocumentReadResolution plain_refused =
      manager.resolveReadValues(plain_prepared, vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(1.0) } }));
    EXPECT_FALSE(plain_refused.problem.empty());
}

TEST(DocumentFormatTest, OpenFormatUsesReadDefaultsAndExplicitOverloadValidates)
{
    struct ReadRecord {
        double a      = 0.0;
        double b      = 0.0;
        bool   empty  = false;
        int    reads  = 0;
    };

    vn::appfw::DocumentManager         manager;
    vn::appfw::DocumentTypeRegistration type;
    type.type_id = u8"open_format_read";
    type.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FormatPayload>();
    };
    ASSERT_TRUE(manager.registerType(type));
    ASSERT_TRUE(manager.registerOpener<FormatPayload>({
      .type_id = u8"open_format_read",
      .open    = [](const FormatPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return std::make_unique<FormatDocument>(u8"open_format_read", payload.title);
      },
    }));

    auto record = std::make_shared<ReadRecord>();
    vn::appfw::CommandParameter a;
    a.name          = u8"a";
    a.kind          = vn::appfw::CommandParameterKind::Double;
    a.default_value = vn::appfw::CommandValue(1.0);
    a.constraint    = vn::appfw::CommandNumberInterval{ vn::appfw::CommandNumberBound{ 0.0, false }, vn::appfw::CommandNumberBound{ 10.0, false } };
    vn::appfw::CommandParameter b;
    b.name          = u8"b";
    b.kind          = vn::appfw::CommandParameterKind::Double;
    b.default_value = vn::appfw::CommandValue(2.0);
    vn::appfw::CommandParameterSet declaration;
    declaration.is_default = true;
    declaration.parameters = { a, b };

    vn::appfw::DocumentFormatRegistration format;
    format.type_id         = u8"open_format_read";
    format.name            = u8"params";
    format.extensions      = { vn::String(u8"ofr") };
    format.read_parameters = declaration;
    format.read_defaults   = [] {
        return vn::appfw::CommandArguments::fromValues({
          { vn::String(u8"a"), vn::appfw::CommandValue(4.0) },
          { vn::String(u8"b"), vn::appfw::CommandValue(5.0) },
        });
    };
    format.read = [record](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments& values,
                           vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        ++record->reads;
        record->empty = values.tokens().empty() && values.values().empty();
        record->a     = values.value<double>(u8"a").value_or(-1.0);
        record->b     = values.value<double>(u8"b").value_or(-1.0);
        auto payload   = std::make_unique<FormatPayload>();
        payload->title = source.address;
        return payload;
    };
    ASSERT_TRUE(manager.registerFormat(format));

    // A format with no read parameters gets an empty canonical record.
    auto plain_record = std::make_shared<ReadRecord>();
    vn::appfw::DocumentFormatRegistration plain;
    plain.type_id    = u8"open_format_read";
    plain.name       = u8"plain";
    plain.extensions = { vn::String(u8"ofp") };
    plain.read       = [plain_record](const vn::appfw::DocumentSource& source, const vn::appfw::CommandArguments& values,
                                vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
        ++plain_record->reads;
        plain_record->empty = values.tokens().empty() && values.values().empty();
        auto payload        = std::make_unique<FormatPayload>();
        payload->title      = source.address;
        return payload;
    };
    ASSERT_TRUE(manager.registerFormat(plain));
    const vn::appfw::DocumentSource source{ u8"file", u8"/tmp/read_parameters.ofr" };
    ASSERT_NE(manager.openFormat(u8"open_format_read", u8"plain", source), nullptr);
    EXPECT_EQ(plain_record->reads, 1);
    EXPECT_TRUE(plain_record->empty);
    EXPECT_EQ(manager.openFormat(u8"open_format_read", u8"plain", source,
                                 vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(1.0) } })),
              nullptr)
      << "a format with no declared parameters refuses supplied values";
    EXPECT_EQ(plain_record->reads, 1);

    // Defaults-only open uses the provider's runtime defaults.
    ASSERT_NE(manager.openFormat(u8"open_format_read", u8"params", source), nullptr);
    EXPECT_EQ(record->reads, 1);
    EXPECT_FALSE(record->empty);
    EXPECT_EQ(record->a, 4.0);
    EXPECT_EQ(record->b, 5.0);

    // Explicit typed values override defaults and are checked through the same validator.
    ASSERT_NE(manager.openFormat(u8"open_format_read", u8"params", source,
                                 vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(7.0) } })),
              nullptr);
    EXPECT_EQ(record->reads, 2);
    EXPECT_EQ(record->a, 7.0);
    EXPECT_EQ(record->b, 5.0);

    // Token-shaped explicit values work through the same overload.
    ASSERT_NE(manager.openFormat(u8"open_format_read", u8"params", source,
                                 vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--a"), vn::String(u8"8"),
                                                                                        vn::String(u8"--b"), vn::String(u8"9") })),
              nullptr);
    EXPECT_EQ(record->reads, 3);
    EXPECT_EQ(record->a, 8.0);
    EXPECT_EQ(record->b, 9.0);

    // Invalid explicit values refuse before the read runs.
    EXPECT_EQ(manager.openFormat(u8"open_format_read", u8"params", source,
                                 vn::appfw::CommandArguments::fromValues({ { vn::String(u8"a"), vn::appfw::CommandValue(99.0) } })),
              nullptr);
    EXPECT_EQ(record->reads, 3);
    EXPECT_EQ(manager.openFormat(u8"open_format_read", u8"params", source,
                                 vn::appfw::CommandArguments(std::vector<vn::String>{ vn::String(u8"--bogus"), vn::String(u8"1") })),
              nullptr);
    EXPECT_EQ(record->reads, 3);
}

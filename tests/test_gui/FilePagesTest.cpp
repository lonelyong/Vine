// The shell's standard Backstage file pages (`FilePages`): Open and Save are built from the registered document
// types and their formats (a readable format with a file suffix is an Open row; a writable format is the Save
// capability) and rebuilt when the registry changes. The cases drive the same class AppShellPlugin installs, over a
// local document manager so the facts are this case's own.

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QIcon>
#include <QImage>
#include <QPixmap>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

#include "FilePages.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/// Page ids the shell's standard file pages carry.
constexpr char8_t kOpenPageId[] = u8"vine.backstage.open";
constexpr char8_t kSavePageId[] = u8"vine.backstage.save";

/// Tiny static inline SVGs (the form a document type's `icon` carries) that QSvgRenderer renders.
constexpr char8_t kCircleSvg[] =
  u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><circle cx="12" cy="12" r="8"/></svg>)SVG";
constexpr char8_t kSquareSvg[] =
  u8R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect x="4" y="4" width="16" height="16"/></svg>)SVG";

/**
 * @brief A window with a Backstage: the surface the file pages are installed into.
 */
struct BackstageWindow {
    std::unique_ptr<guifw::MainWindow> window = std::make_unique<guifw::MainWindow>();

    BackstageWindow()
    {
        window->setBackstage(new guifw::Backstage(window.get()));
    }

    guifw::Backstage& backstage() const
    {
        return *window->backstage();
    }
};

/// The content payload the test types hand to their formats' writes.
struct FilePagesPayload final : public vn::Object {
    VN_OBJECT_META_DECL;
};

VN_OBJECT_META_IMPL(FilePagesPayload, vn::Object)

/**
 * @brief A document type registration with a content callback, so a writable format can be registered for it.
 */
vn::appfw::DocumentTypeRegistration documentType(const char8_t* type_id, const char8_t* display_name, const char8_t* icon)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = type_id;
    registration.display_name = display_name;
    if (icon != nullptr) {
        registration.icon = icon;
    }
    registration.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<FilePagesPayload>();
    };
    return registration;
}

/**
 * @brief One format of a type: its name, suffix hints and which codec callbacks it carries.
 */
vn::appfw::DocumentFormatRegistration documentFormat(const char8_t* type_id, const char8_t* name,
                                                     std::vector<vn::String> extensions, bool readable, bool writable)
{
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = type_id;
    format.name       = name;
    format.extensions = std::move(extensions);
    if (readable) {
        format.read = [](const vn::appfw::DocumentSource&, vn::progress::ProgressRange) -> std::unique_ptr<vn::Object> {
            return std::make_unique<FilePagesPayload>();
        };
    }
    if (writable) {
        format.write = [](const vn::Object&, const vn::appfw::DocumentSource&) { return true; };
    }
    return format;
}

} // namespace

TEST(FilePagesTest, OpenAndSavePagesAreBuiltFromTheTypeRegistry)
{
    BackstageWindow             window;
    vn::appfw::DocumentManager  documents;
    vn::app_shell::FilePages    pages;
    pages.install(*window.window, vn::appfw::CommandPolicy{}, documents);

    // Nothing registered: no page exists to be empty.
    EXPECT_EQ(window.backstage().findPage(kOpenPageId), nullptr);
    EXPECT_EQ(window.backstage().findPage(kSavePageId), nullptr);

    // A readable format with a file suffix is the type's open door: one Open row, no Save page yet.
    ASSERT_TRUE(documents.registerType(documentType(u8"file_pages_open_only", u8"Open only", kCircleSvg)));
    EXPECT_EQ(window.backstage().findPage(kOpenPageId), nullptr) << "no readable format: no open row";
    ASSERT_TRUE(documents.registerFormat(documentFormat(u8"file_pages_open_only", u8"one", { vn::String(u8"one") }, true, false)));

    guifw::BackstagePage* open = window.backstage().findPage(kOpenPageId);
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->role(), guifw::BackstagePageRole::Open);
    EXPECT_EQ(open->provider(), vn::String(u8"app_shell.files"));
    ASSERT_EQ(open->numItems(), 1);
    guifw::RibbonAction* item = open->itemAt(0);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text(), vn::String(u8"Open only"));
    EXPECT_EQ(item->command(), vn::String(u8"open_document_source"));
    ASSERT_TRUE(item->arguments().value<vn::String>(u8"type").has_value());
    EXPECT_EQ(*item->arguments().value<vn::String>(u8"type"), vn::String(u8"file_pages_open_only"))
      << "the row binds the framework's open flow with the type id";
    EXPECT_FALSE(item->icon().isNull()) << "the type's inline-SVG icon reaches the row";
    EXPECT_EQ(window.backstage().findPage(kSavePageId), nullptr);

    // A type with readable + writable formats brings the Save page up; Open lists both types in registry order.
    ASSERT_TRUE(documents.registerType(documentType(u8"file_pages_saveable", u8"Saveable", kSquareSvg)));
    ASSERT_TRUE(documents.registerFormat(documentFormat(u8"file_pages_saveable", u8"two", { vn::String(u8"sav") }, true, true)));

    open = window.backstage().findPage(kOpenPageId);
    ASSERT_NE(open, nullptr);
    ASSERT_EQ(open->numItems(), 2);
    EXPECT_EQ(open->itemAt(0)->command(), vn::String(u8"open_document_source"));
    EXPECT_EQ(open->itemAt(1)->text(), vn::String(u8"Saveable"));
    EXPECT_EQ(open->itemAt(1)->command(), vn::String(u8"open_document_source"));
    ASSERT_TRUE(open->itemAt(1)->arguments().value<vn::String>(u8"type").has_value());
    EXPECT_EQ(*open->itemAt(1)->arguments().value<vn::String>(u8"type"), vn::String(u8"file_pages_saveable"));
    EXPECT_NE(open->itemAt(0)->icon().value().pixmap(24).toImage(),
              open->itemAt(1)->icon().value().pixmap(24).toImage())
      << "each row shows its own type's icon";

    guifw::BackstagePage* save = window.backstage().findPage(kSavePageId);
    ASSERT_NE(save, nullptr);
    EXPECT_EQ(save->role(), guifw::BackstagePageRole::Save);
    EXPECT_EQ(save->provider(), vn::String(u8"app_shell.files"));
    ASSERT_EQ(save->numItems(), 2);
    EXPECT_EQ(save->itemAt(0)->command(), vn::String(u8"save_document"));
    EXPECT_EQ(save->itemAt(1)->command(), vn::String(u8"save_document_as"));

    // A type with no readable format contributes no Open row.
    ASSERT_TRUE(documents.registerType(documentType(u8"file_pages_plain", u8"Plain", nullptr)));
    open = window.backstage().findPage(kOpenPageId);
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->numItems(), 2);
}

TEST(FilePagesTest, SavePageFollowsCanSaveNotTheSuffixHints)
{
    BackstageWindow            window;
    vn::appfw::DocumentManager documents;
    vn::app_shell::FilePages   pages;
    pages.install(*window.window, vn::appfw::CommandPolicy{}, documents);

    ASSERT_TRUE(documents.registerType(documentType(u8"file_pages_save_no_suffix", u8"No suffix", nullptr)));
    // One suffix-less readable + writable format: can_save is true (the capability), save_extensions is empty (no hint)
    // and there is no file open flow (no file suffix).
    ASSERT_TRUE(documents.registerFormat(documentFormat(u8"file_pages_save_no_suffix", u8"memory", {}, true, true)));

    ASSERT_NE(window.backstage().findPage(kSavePageId), nullptr) << "can_save is the capability; the suffix list is only a hint";
    EXPECT_EQ(window.backstage().findPage(kOpenPageId), nullptr) << "a format with no file suffix has no file open flow";

    const std::optional<vn::appfw::DocumentTypeInfo> info = documents.typeInfo(u8"file_pages_save_no_suffix");
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->can_save);
    EXPECT_TRUE(info->save_extensions.empty());
}

TEST(FilePagesTest, HiddenCommandsLeaveNoRowAndAPageWithNoRowIsNotAdded)
{
    BackstageWindow            window;
    vn::appfw::DocumentManager documents;

    ASSERT_TRUE(documents.registerType(documentType(u8"file_pages_hidable", u8"Hidable", nullptr)));
    ASSERT_TRUE(documents.registerFormat(documentFormat(u8"file_pages_hidable", u8"hdd", { vn::String(u8"hdd") }, true, true)));

    vn::appfw::CommandPolicy policy;
    policy.hidden       = { vn::String(u8"save_document"), vn::String(u8"save_document_as") };
    vn::app_shell::FilePages pages;
    pages.install(*window.window, policy, documents);

    guifw::BackstagePage* open = window.backstage().findPage(kOpenPageId);
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->numItems(), 1);
    EXPECT_EQ(open->itemAt(0)->command(), vn::String(u8"open_document_source"));
    EXPECT_EQ(window.backstage().findPage(kSavePageId), nullptr) << "both save entries hidden: no Save page";

    // Hiding the open flow as well leaves no Open page either.
    policy.hidden.push_back(vn::String(u8"open_document_source"));
    pages.install(*window.window, policy, documents);
    EXPECT_EQ(window.backstage().findPage(kOpenPageId), nullptr);
    EXPECT_EQ(window.backstage().findPage(kSavePageId), nullptr);

    // Installing with nothing hidden again brings both pages back; uninstall withdraws them.
    pages.install(*window.window, vn::appfw::CommandPolicy{}, documents);
    ASSERT_NE(window.backstage().findPage(kOpenPageId), nullptr);
    ASSERT_NE(window.backstage().findPage(kSavePageId), nullptr);
    pages.uninstall();
    EXPECT_EQ(window.backstage().findPage(kOpenPageId), nullptr);
    EXPECT_EQ(window.backstage().findPage(kSavePageId), nullptr);
}

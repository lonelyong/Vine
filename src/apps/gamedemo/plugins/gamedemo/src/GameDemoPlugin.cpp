#include "GameDemoPlugin.hpp"

#include <memory>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/PluginLoadContext.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/GuiOptions.hpp>
#include <vine/appfw/plugin_export.hpp>
#include <vine/logging/Log.hpp>

#include "GameDemoMark.hpp"
#include "GameDocument.hpp"
#include "GameView.hpp"

namespace gamedemo
{

namespace
{

/**
 * @brief Registers the `gamedemo.world` document type and its create factory.
 *
 * @param app Host application; borrowed.
 */
void registerDocumentType(vn::appfw::Application& app)
{
    auto* documents = app.documentManager();
    if (documents == nullptr) {
        return;
    }
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = GameDocument::kTypeId;
    registration.display_name = u8"Game Demo";
    registration.description  = u8"First-person walking demo in a generated 3D plaza";
    registration.create       = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        return std::make_unique<GameDocument>();
    };
    if (!documents->registerType(registration)) {
        VN_LOGW("gamedemo: the '{}' document type was not registered", "gamedemo.world");
    }
}

/**
 * @brief Registers the view factory for the demo document type on a GUI application.
 *
 * @param app Host application; borrowed.
 */
void registerView(vn::appfw::Application& app)
{
    auto* gui_app = dynamic_cast<vn::appfw::gui::GuiApplication*>(&app);
    auto* views   = gui_app != nullptr ? gui_app->viewRegistry() : nullptr;
    if (views == nullptr) {
        return;
    }
    if (!views->registerView(GameDocument::kTypeId, [](vn::appfw::Document& document) -> std::unique_ptr<vn::appfw::gui::DocumentView> {
            auto* demo_document = dynamic_cast<GameDocument*>(&document);
            if (demo_document == nullptr) {
                return nullptr;
            }
            return std::make_unique<GameView>(*demo_document);
        })) {
        VN_LOGW("gamedemo: the view for '{}' was not registered", "gamedemo.world");
    }
}

} // namespace

GameDemoPlugin::GameDemoPlugin() = default;

GameDemoPlugin::~GameDemoPlugin() = default;

vn::async::Task<void> GameDemoPlugin::load(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr) {
        co_return;
    }
    registerDocumentType(*app);
    if (app->hasCapability(vn::appfw::HostCapability::Render)) {
        registerView(*app);
    }
    co_return;
}

vn::async::Task<void> GameDemoPlugin::postLoad(vn::appfw::PluginLoadContext* context)
{
    auto* app = context != nullptr ? context->application() : nullptr;
    if (app == nullptr || !app->hasCapability(vn::appfw::HostCapability::Render)) {
        co_return;
    }
    // `--open <type>` is the shell's explicit request; do not add a second document beside it.
    if (!vn::appfw::gui::parseGuiInvocation().open_type_id.empty()) {
        co_return;
    }
    auto* documents = app->documentManager();
    if (documents == nullptr || !documents->documents().empty()) {
        co_return;
    }
    const vn::rptr<vn::appfw::Document> document = documents->create(GameDocument::kTypeId);
    if (document == nullptr) {
        VN_LOGW("gamedemo: the default demo document could not be created");
        co_return;
    }
    if (!documents->setCurrent(document)) {
        VN_LOGW("gamedemo: the default demo document could not be made current");
    }
    co_return;
}

} // namespace gamedemo

// The plugin's icon is the product's application mark, generated from gui/res/gamedemo.svg so the executable and the
// plugin manager cannot show two different marks.
VN_DECLARE_PLUGIN(gamedemo::GameDemoPlugin,
                  u8"4f8a2c61-6b1e-4a7d-9c35-2e7d0a9b1f64",
                  u8"gamedemo",
                  u8"Game Demo",
                  u8"1.0.0",
                  u8"1.0.0",
                  u8"First-person walking demo in a generated 3D plaza",
                  u8"Vine",
                  u8"dev@vine.example",
                  u8"https://github.com/vine/gamedemo",
                  vn::apps::GameDemoMarkSvg,
                  { u8"app_shell" })

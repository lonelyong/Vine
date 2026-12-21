#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>

#include <QElapsedTimer>

#include <vine/Events.hpp>

#include <vine/appfw/AppInfo.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/EventBus.hpp>
#include <vine/appfw/MainThreadDispatcher.hpp>
#include <vine/appfw/PluginManager.hpp>
#include <vine/appfw/RecentDirectories.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/ServiceManager.hpp>
#include <vine/appfw/UserIO.hpp>

#include <vine/appfw/ConfigSnapshot.hpp>

#include "TranslationCatalog.hpp"

class QCoreApplication;

VN_APPFW_NS_BEGIN

class Application;
class StartupProgress;

struct ApplicationData {
    /**
     * @brief Releases every member in the reverse of the declaration order below.
     *
     * @details
     * - The order is deliberate: the members are declared in the reverse of the sequence the legacy explicit deletes
     *   ran (the user I/O first, the main-thread dispatcher last), so destruction keeps that sequence.
     * - The Qt application object is destroyed last, which is what lets the process construct the next Application.
     */
    virtual ~ApplicationData();

    /// The process-wide Qt application object a leaf stores here: a QCoreApplication for a headless host, the
    /// QApplication a GUI leaf builds instead (see GuiApplication). Declared FIRST, so it is destroyed LAST -
    /// Qt drops the application object in its destructor, which is what lets the process construct the next
    /// Application (Qt asserts that only one exists at a time), and every Qt-using member below - UserIO's
    /// widgets above all - has to be gone before that happens.
    std::unique_ptr<QCoreApplication> app;

    /// UI language this process resolved in initialize(); empty before it. The plugin loader installs each plugin's
    /// catalog in this language, so the fact is read from its owner instead of being repeated in a process-wide registry.
    String language_tag;

    /// The raw `general.language` value the tag was resolved from ("system", "en", "zh_CN"). Kept next to the tag so
    /// the startup log can tell "the user chose English" apart from "the system language resolved to English".
    String language_setting;

    /// Catalogs of the application itself: Qt's own text, then the framework's. Declared next to `app` so they are
    /// destroyed after every other member - the windows included - and while the Qt application object is still alive,
    /// which is what makes their removal safe.
    TranslationCatalog qt_catalog;
    TranslationCatalog framework_catalog;

    std::unique_ptr<MainThreadDispatcher> main_dispatcher;
    std::unique_ptr<EventBus>             event_bus;
    std::unique_ptr<ConfigRegistry>       config_registry;
    std::unique_ptr<ConfigManager>        config_manager;
    std::unique_ptr<DocumentManager>      document_manager;
    /// Built in initialize() after the configuration file is loaded, because both read their persisted state there
    /// (see Application::recentDocuments() / recentDirectories()); declared after the two managers they borrow, so
    /// they are destroyed before them.
    std::unique_ptr<RecentDocuments>      recent_documents;
    std::unique_ptr<RecentDirectories>    recent_directories;
    std::unique_ptr<CommandManager>       command_manager;
    std::unique_ptr<ServiceManager>       service_manager;
    std::unique_ptr<PluginManager>        plugin_manager;
    std::unique_ptr<UserIO>               user_io;

    /// Startup progress sink of this boot; created just before the first phase and destroyed right after the last one
    /// (both by Application::startupSequence(), which owns the boot).
    std::unique_ptr<StartupProgress> startup_progress;

    /// The boot-over notification (see Application::bootFinished()): fired after the sink above is gone and before the
    /// host serves, so a plugin's first top-level command is admitted. Declared beside the sink because it is the same
    /// fact's other half - "the boot is over" said to whoever listens.
    Event<Application, EventArgs> boot_finished;

    /// When the host asked the application to run (run()), for the diagnostic that says how long the boot took to reach
    /// the point where the startup work may start. The reader is a subobject that runs from inside the loop, so a local
    /// variable in run() cannot carry the start point.
    QElapsedTimer startup_requested_at;

    int    argc = 0;
    char** argv = nullptr;

    /// JSON file used to persist the ConfigManager; empty disables persistence.
    std::filesystem::path config_file;

    /// The values this run started with, captured once in initialize(): what "needs a restart" is measured against
    /// (see Application::pendingRestartKeys()). Taken before anything applies the configuration, so it is the stored
    /// state, not the resolved one.
    ConfigSnapshot startup_config;

    /// Tag registries record as the owner of what is being registered right now (Application::setRegistrationOwner()):
    /// the plugin loader sets it around a plugin's registration, and every registry reads it instead of keeping its own
    /// copy of the same fact.
    ///
    /// Guarded, because the loader writes it on the application thread while a registry may read it from whichever
    /// thread it is registering on (a worker starting a document type, for instance).
    mutable std::mutex registration_owner_mutex;
    String             registration_owner;

    /// Host profile and product-level plugin policy (AppConfig::host / AppConfig::plugins).
    AppHost      host;
    PluginPolicy plugin_policy;

    /// Product-level command selection (AppConfig::commands): the registry refuses an excluded name, and catalogue
    /// builders keep a hidden command off generated items.
    CommandPolicy command_policy;

    /// Whether the configuration file is read and/or written (AppConfig::config_persistence).
    ConfigPersistence config_persistence = ConfigPersistence::ReadWrite;

    /// What the application is (AppConfig::info), with an empty name resolved to AppConfig::name.
    AppInfo app_info;

    /// True while run() is inside the main loop. The teardown belongs after the loop has
    /// stopped, and shutdown() reports a call that arrives before that instead of trusting
    /// the caller to know - it cannot tell "the loop is running" any other way. Atomic because both readers may be
    /// another thread: shutdown() warns from whichever thread calls it, and exit() uses it to honour "no loop, no
    /// effect" for a caller that is not on the application thread.
    std::atomic<bool> loop_running{ false };

    /// Set by shutdown() when it finds a boot still in flight: the loop stopped while one of its phases was waiting, so
    /// the phases still to come are skipped (see Application::bootAbandoned()) instead of putting a main window on
    /// screen in an application that is already being torn down.
    bool boot_abandoned = false;
};

VN_APPFW_NS_END

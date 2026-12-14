#include <vine/appfw/gui/PluginManagerDialog.hpp>

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QDialog>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QSvgRenderer>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "Convert.hpp"
#include "GuiText.hpp"
#include "TableStyle.hpp"
#include "WindowData.hpp"
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/Plugin.hpp>

VN_APPFWGUI_NS_BEGIN

namespace
{

QString joinStrings(const std::vector<String>& list)
{
    QString result;
    bool    first = true;
    for (const auto& s : list) {
        if (!first) {
            result += QStringLiteral(", ");
        }
        result += Convert::toQString(s);
        first = false;
    }
    return result.isEmpty() ? QStringLiteral("—") : result;
}

/**
 * @brief Returns the discovery entry a row key names, or nullptr when unknown.
 *
 * A winning plugin is keyed by its name; a shadowed copy or an unusable library is keyed by its library path, because
 * several rows can share one name.
 */
const vn::appfw::PluginEntry* findEntry(const std::vector<vn::appfw::PluginEntry>& entries, const String& key)
{
    for (const auto& entry : entries) {
        if (!entry.path.empty() && String(entry.path.u8string()) == key) {
            return &entry;
        }
    }
    for (const auto& entry : entries) {
        if (entry.info.name == key && entry.state != vn::appfw::PluginState::Shadowed && entry.state != vn::appfw::PluginState::Unavailable) {
            return &entry;
        }
    }
    return nullptr;
}

/**
 * @brief Converts a vn::String (UTF-8) to a filesystem path.
 */
std::filesystem::path toPath(const String& text)
{
    return std::filesystem::path(std::u8string(text));
}

/**
 * @brief Returns the registration a plugin library was discovered through, or nullptr.
 *
 * A registration points either at the library file itself or at a directory
 * that holds it (see PluginManager::installPlugin).
 */
const vn::appfw::PluginRegistration* findRegistration(const std::vector<vn::appfw::PluginRegistration>& registrations, const std::filesystem::path& library)
{
    for (const auto& registration : registrations) {
        const std::filesystem::path path = toPath(registration.path);
        if (library == path || library.parent_path() == path) {
            return &registration;
        }
    }
    return nullptr;
}

/**
 * @brief Returns the scope of a plugin as shown in the detail page.
 */
QString scopeLabel(vn::appfw::PluginScope scope)
{
    switch (scope) {
    case vn::appfw::PluginScope::BuiltIn: return translate("appfw", "Ships with the application");
    case vn::appfw::PluginScope::AllUsers: return translate("appfw", "All users");
    case vn::appfw::PluginScope::User: return translate("appfw", "Current user only");
    }
    return translate("appfw", "Unknown");
}

/**
 * @brief Renders a list row as inactive, for a plugin that will not run.
 */
void greyOut(QListWidgetItem* item)
{
    QFont font = item->font();
    font.setItalic(true);
    item->setFont(font);
    item->setForeground(QBrush(QColor(140, 140, 140)));
}

/// Fallback plugin icon, used when a plugin declares none (PluginInfo::icon).
///
/// A module glyph in plain shapes, because the host renders icons with
/// QSvgRenderer, which supports a static (Tiny) SVG subset: no scripts, no
/// external references, no filters.
constexpr const char* kDefaultPluginIconSvg =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><g fill="none" stroke="#5b8def" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"><rect x="6.5" y="6.5" width="11" height="11" rx="2.5"/><path d="M10 3v3.5M14 3v3.5M10 17.5V21M14 17.5V21M3 10h3.5M3 14h3.5M17.5 10H21M17.5 14H21"/></g></svg>)SVG";

/**
 * @brief Renders an inline SVG at the given logical size.
 *
 * Returns a null pixmap when the source is not a usable SVG, so the caller can
 * fall back to the default icon; that keeps a broken icon of a third-party
 * plugin from showing up as an empty row in the list.
 */
QPixmap renderSvgIcon(const QString& svg, int size)
{
    QSvgRenderer renderer(svg.toUtf8());
    if (!renderer.isValid() || size <= 0) {
        return {};
    }

    // Render at the device pixel ratio so the icon stays crisp on a HiDPI screen.
    const qreal ratio = qGuiApp != nullptr ? qGuiApp->devicePixelRatio() : 1.0;
    QPixmap     pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    renderer.render(&painter);
    return pixmap;
}

/**
 * @brief Returns the short state label shown next to a plugin's name.
 *
 * @param entry Discovery entry, or nullptr when the plugin is unknown.
 * @return The state, e.g. "Loaded" or "Skipped by the application".
 */
QString stateLabel(const vn::appfw::PluginEntry* entry)
{
    if (entry == nullptr) {
        return translate("appfw", "Metadata missing");
    }
    switch (entry->state) {
    case vn::appfw::PluginState::Unavailable: return translate("appfw", "Unusable");
    case vn::appfw::PluginState::Shadowed: return translate("appfw", "Shadowed");
    case vn::appfw::PluginState::Discovered: return translate("appfw", "Not loaded");
    case vn::appfw::PluginState::Loaded: return translate("appfw", "Loaded");
    case vn::appfw::PluginState::SkippedByHost: return translate("appfw", "Skipped by the application");
    case vn::appfw::PluginState::DeniedByPolicy: return translate("appfw", "Not selected by the product");
    case vn::appfw::PluginState::DisabledByPolicy: return translate("appfw", "Disabled for all users");
    case vn::appfw::PluginState::DisabledByUser: return translate("appfw", "Disabled");
    case vn::appfw::PluginState::BlockedByDependency: return translate("appfw", "Blocked by a dependency");
    }
    return translate("appfw", "Unknown");
}

/**
 * @brief Returns the reason why a plugin is (not) running.
 *
 * The badge is the glance, this sentence is the explanation shown on the detail
 * page and in the row tooltip.
 *
 * @param entry Discovery entry, or nullptr when the plugin is unknown.
 * @return The explanation.
 */
QString stateExplanation(const vn::appfw::PluginEntry* entry)
{
    if (entry == nullptr) {
        return translate(
            "appfw",
            "No metadata for this plugin: the library is no longer where it was registered, or the file the registration points at cannot be read.");
    }
    const QString detail = entry->detail.empty() ? QString() : QStringLiteral(" ") + Convert::toQString(entry->detail);
    switch (entry->state) {
    case vn::appfw::PluginState::Unavailable:
        return translate("appfw",
                         "Unusable: the library is there, but this framework refuses it - it is not a Vine plugin, or its ABI revision or "
                         "minimum framework version does not match.") +
               detail;
    case vn::appfw::PluginState::Shadowed:
        return translate("appfw", "Shadowed: a same-name copy from a higher-precedence location is the one that loads.") +
               (entry->shadowed_by.empty() ? QString() : translate("appfw", " The winner is ") + Convert::toQString(entry->shadowed_by));
    case vn::appfw::PluginState::Discovered:
        return translate("appfw", "Enabled but not loaded: a dependency is missing or the load failed - see the log.");
    case vn::appfw::PluginState::Loaded:
        return translate("appfw",
                         "Loaded: its commands and configuration are in effect; it is unloaded in reverse dependency order when the application exits.");
    case vn::appfw::PluginState::SkippedByHost:
        return translate("appfw",
                         "Skipped by the program: the host put this plugin on its skip list, so it was not loaded this run and only the program can undo that "
                         "(a launch option or program logic).");
    case vn::appfw::PluginState::DeniedByPolicy:
        return translate("appfw", "Not selected by the product's plugin policy; only the product can change that.");
    case vn::appfw::PluginState::DisabledByPolicy:
        return translate("appfw", "Disabled for every user by its registration file; only an administrator can change that.");
    case vn::appfw::PluginState::DisabledByUser:
        return translate("appfw",
                         "Disabled: not loaded this run, so it has no commands or configuration; it stays unloaded after a restart. Enable it with the button "
                         "on the right or the context menu.");
    case vn::appfw::PluginState::BlockedByDependency:
        return translate("appfw", "A declared dependency cannot be loaded.") + detail;
    }
    return translate("appfw", "Unknown state.");
}

/**
 * @brief Returns the stylesheet of the state badge for a plugin.
 */
QString badgeStyle(const vn::appfw::PluginEntry* entry)
{
    // Explicit colors on purpose: the badge has to read as a state in both the
    // light and the dark theme, and palette roles do not survive a stylesheet.
    const char* background = "#eceff1";
    const char* foreground = "#37474f";
    if (entry != nullptr) {
        switch (entry->state) {
        case vn::appfw::PluginState::Loaded:
            background = "#e8f5e9";
            foreground = "#1b5e20";
            break;
        case vn::appfw::PluginState::SkippedByHost:
            background = "#ede7f6";
            foreground = "#4527a0";
            break;
        case vn::appfw::PluginState::DeniedByPolicy:
        case vn::appfw::PluginState::DisabledByPolicy:
        case vn::appfw::PluginState::DisabledByUser:
            background = "#fff3e0";
            foreground = "#b25000";
            break;
        case vn::appfw::PluginState::Unavailable:
            background = "#ffebee";
            foreground = "#b71c1c";
            break;
        case vn::appfw::PluginState::BlockedByDependency:
        case vn::appfw::PluginState::Shadowed:
        case vn::appfw::PluginState::Discovered:
            break;
        }
    }
    return QStringLiteral("background:%1; color:%2; border-radius:9px; padding:3px 10px; font-weight:600;")
        .arg(QString::fromLatin1(background), QString::fromLatin1(foreground));
}

} // namespace

VN_OBJECT_META_IMPL(PluginManagerDialog, Window)

struct PluginManagerDialog::Impl : public WindowData {
    vn::appfw::PluginManager* manager        = nullptr;
    QLineEdit*                filter         = nullptr;
    QListWidget*              list           = nullptr;
    QPushButton*              load_btn       = nullptr;
    QToolButton*              install_btn    = nullptr;
    QStackedWidget*           stack          = nullptr;
    QLabel*                   icon_label     = nullptr;
    QLabel*                   title_label    = nullptr;
    QLabel*                   subtitle_label = nullptr;
    QLabel*                   meta_label     = nullptr;
    QLabel*                   status_badge   = nullptr;
    QLabel*                   status_label   = nullptr;
    QLabel*                   desc_label     = nullptr;
    QLabel*                   id_label       = nullptr;
    QLabel*                   version_label  = nullptr;
    QLabel*                   scope_label    = nullptr;
    QLabel*                   dep_label      = nullptr;
    QLabel*                   uuid_label     = nullptr;
    QLabel*                   path_label     = nullptr;
    QLabel*                   built_label    = nullptr;
    QLabel*                   email_label    = nullptr;
    QLabel*                   repo_label     = nullptr;
    QLabel*                   message_label  = nullptr;
    QTableWidget*             cmd_table      = nullptr;
    QTableWidget*             cfg_table      = nullptr;
    QPushButton*              toggle_btn     = nullptr;
    QPushButton*              uninstall_btn  = nullptr;

    /// Repository URL of the selected plugin; the info tab links to it.
    QString current_repo;

    /// The list this dialog shows, filled by refresh() and reused by every detail/action handler.
    ///
    /// One manager query per refresh, not one per selection: pluginEntries() reads the registration files (it resolves
    /// the policy at query time), so asking it again for the detail page, the toggle and the context menu would turn one
    /// click into four directory walks.
    std::vector<vn::appfw::PluginEntry> entries;

    /// The registrations behind `entries`, read with them (same reason).
    std::vector<vn::appfw::PluginRegistration> registrations;

    /// Rendered icons, keyed by "<size>|<svg source>": the list is rebuilt on every
    /// refresh, and re-rendering the same SVG each time would be wasteful.
    QHash<QString, QPixmap> icons;

    /**
     * @brief Returns the icon of a plugin, falling back to the default icon.
     *
     * @param svg_source PluginInfo::icon of the plugin; empty means "use the default".
     * @param size       Logical icon size in pixels.
     * @return The icon; never the null icon, unless the default itself is unusable.
     */
    QPixmap iconFor(const vn::String& svg_source, int size)
    {
        const QString declared = Convert::toQString(svg_source);
        const QString key      = QStringLiteral("%1|%2").arg(size).arg(declared);
        if (const auto known = icons.find(key); known != icons.end()) {
            return known.value();
        }

        QPixmap pixmap = declared.isEmpty() ? QPixmap() : renderSvgIcon(declared, size);
        if (pixmap.isNull()) {
            pixmap = renderSvgIcon(QString::fromUtf8(kDefaultPluginIconSvg), size);
        }
        icons.insert(key, pixmap);
        return pixmap;
    }
};

PluginManagerDialog::PluginManagerDialog(vn::appfw::PluginManager* manager)
  : Window(new Impl(), new QDialog())
{
    auto* data    = dptr();
    data->manager = manager;

    auto* root = impl<QDialog>();
    root->setWindowTitle(translate("appfw", "Plugin manager"));

    auto* outer = new QVBoxLayout(root);
    outer->setContentsMargins(10, 10, 10, 8);
    outer->setSpacing(8);

    auto* splitter = new QSplitter(Qt::Horizontal, root);
    splitter->setChildrenCollapsible(false);
    outer->addWidget(splitter, 1);

    // Left pane: the filter, the plugin list and the two "bring a plugin in" actions.
    auto* left     = new QWidget(splitter);
    auto* left_lay = new QVBoxLayout(left);
    left_lay->setContentsMargins(0, 0, 0, 0);
    left_lay->setSpacing(6);

    data->filter = new QLineEdit(left);
    data->filter->setPlaceholderText(translate("appfw", "Filter by name / display name / vendor / description"));
    data->filter->setClearButtonEnabled(true);
    left_lay->addWidget(data->filter);

    data->list = new QListWidget(left);
    data->list->setSelectionMode(QAbstractItemView::SingleSelection);
    data->list->setContextMenuPolicy(Qt::CustomContextMenu);
    data->list->setIconSize(QSize(20, 20));
    data->list->setUniformItemSizes(true);
    left_lay->addWidget(data->list, 1);

    data->load_btn = new QPushButton(translate("appfw", "Load a plugin…"), left);
    data->load_btn->setToolTip(translate("appfw", "Load and run it now, without writing a registration (it is gone after a restart)."));

    data->install_btn = new QToolButton(left);
    data->install_btn->setText(translate("appfw", "Install a plugin"));
    data->install_btn->setPopupMode(QToolButton::InstantPopup);
    data->install_btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    data->install_btn->setToolTip(
        translate("appfw", "Install a plugin (a library, or the directory that holds it); it is copied into your plugin directory and loaded after a restart."));
    auto*    install_menu      = new QMenu(data->install_btn);
    auto*    user_menu         = install_menu->addMenu(translate("appfw", "Current user only"));
    QAction* user_library      = user_menu->addAction(translate("appfw", "A plugin library…"));
    QAction* user_directory    = user_menu->addAction(translate("appfw", "A plugin directory…"));
    auto*    all_users_menu    = install_menu->addMenu(translate("appfw", "All users"));
    QAction* all_users_library = all_users_menu->addAction(translate("appfw", "A plugin library…"));
    QAction* all_users_dir     = all_users_menu->addAction(translate("appfw", "A plugin directory…"));
    data->install_btn->setMenu(install_menu);

    auto* list_actions = new QHBoxLayout();
    list_actions->setSpacing(6);
    list_actions->addWidget(data->load_btn);
    list_actions->addWidget(data->install_btn);
    list_actions->addStretch();
    left_lay->addLayout(list_actions);

    splitter->addWidget(left);

    // Right pane: a placeholder and the detail page, in a stack.
    data->stack = new QStackedWidget(splitter);

    // Placeholder: what the dialog is for, so an empty right pane is not a blank.
    auto* placeholder     = new QWidget(data->stack);
    auto* placeholder_lay = new QVBoxLayout(placeholder);
    placeholder_lay->addStretch();

    auto* placeholder_icon = new QLabel(placeholder);
    placeholder_icon->setPixmap(renderSvgIcon(QString::fromUtf8(kDefaultPluginIconSvg), 64));
    placeholder_icon->setAlignment(Qt::AlignCenter);

    auto* placeholder_text = new QLabel(translate("appfw", "Select a plugin to see its details"), placeholder);
    placeholder_text->setAlignment(Qt::AlignCenter);
    QFont placeholder_font = placeholder_text->font();
    placeholder_font.setPointSizeF(placeholder_font.pointSizeF() + 1.0);
    placeholder_text->setFont(placeholder_font);

    auto* placeholder_hint =
        new QLabel(translate("appfw", "The details page shows origin, dependencies, commands and configuration, and offers the actions that apply."),
                   placeholder);
    placeholder_hint->setAlignment(Qt::AlignCenter);
    placeholder_hint->setStyleSheet(QStringLiteral("color: gray;"));

    placeholder_lay->addWidget(placeholder_icon);
    placeholder_lay->addSpacing(6);
    placeholder_lay->addWidget(placeholder_text);
    placeholder_lay->addWidget(placeholder_hint);
    placeholder_lay->addStretch();
    data->stack->addWidget(placeholder);

    // The detail page scrolls: the header and the tab pages must not be squashed
    // by a small window (and the tables keep their own scrollbars).
    auto* detail_scroll = new QScrollArea(data->stack);
    detail_scroll->setWidgetResizable(true);
    detail_scroll->setFrameShape(QFrame::NoFrame);

    auto* detail     = new QWidget(detail_scroll);
    auto* detail_lay = new QVBoxLayout(detail);
    detail_lay->setContentsMargins(12, 4, 8, 4);
    detail_lay->setSpacing(10);
    detail_scroll->setWidget(detail);
    data->stack->addWidget(detail_scroll);

    // Header: icon, display name, identity line, vendor contact and state badge.
    auto* header     = new QWidget(detail);
    auto* header_lay = new QHBoxLayout(header);
    header_lay->setContentsMargins(0, 0, 0, 0);
    header_lay->setSpacing(12);

    data->icon_label = new QLabel(header);
    data->icon_label->setFixedSize(56, 56);
    data->icon_label->setAlignment(Qt::AlignCenter);
    header_lay->addWidget(data->icon_label, 0, Qt::AlignTop);

    auto* title_col = new QVBoxLayout();
    title_col->setSpacing(2);

    data->title_label = new QLabel(header);
    QFont title_font  = data->title_label->font();
    title_font.setPointSizeF(title_font.pointSizeF() + 3.0);
    title_font.setBold(true);
    data->title_label->setFont(title_font);
    data->title_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    data->title_label->setWordWrap(true);

    data->subtitle_label = new QLabel(header);
    data->subtitle_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    data->subtitle_label->setStyleSheet(QStringLiteral("color: gray;"));

    data->meta_label = new QLabel(header);
    data->meta_label->setTextFormat(Qt::RichText);
    data->meta_label->setOpenExternalLinks(true);
    data->meta_label->setWordWrap(true);

    title_col->addWidget(data->title_label);
    title_col->addWidget(data->subtitle_label);
    title_col->addWidget(data->meta_label);
    title_col->addStretch();
    header_lay->addLayout(title_col, 1);

    data->status_badge = new QLabel(header);
    data->status_badge->setAlignment(Qt::AlignCenter);
    header_lay->addWidget(data->status_badge, 0, Qt::AlignTop);
    detail_lay->addWidget(header);

    // The badge is the glance; this line is the reason (and what to do about it).
    data->status_label = new QLabel(detail);
    data->status_label->setWordWrap(true);
    data->status_label->setFrameShape(QFrame::StyledPanel);
    data->status_label->setMargin(6);
    data->status_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detail_lay->addWidget(data->status_label);

    // Actions: showDetail() shows only the ones that can take effect.
    data->toggle_btn    = new QPushButton(translate("appfw", "Disable plugin"), detail);
    data->uninstall_btn = new QPushButton(translate("appfw", "Uninstall plugin"), detail);
    data->toggle_btn->setToolTip(
        translate("appfw", "This only records a preference; it does not touch the running application and takes effect on the next start."));
    data->uninstall_btn->setToolTip(translate("appfw", "Removes the plugin and its registration, so it is not loaded after a restart."));

    auto* action_row = new QHBoxLayout();
    action_row->setSpacing(6);
    action_row->addWidget(data->toggle_btn);
    action_row->addWidget(data->uninstall_btn);
    action_row->addStretch();
    detail_lay->addLayout(action_row);
    data->toggle_btn->setVisible(false);
    data->uninstall_btn->setVisible(false);

    // The details are tabs: one facet at a time stays readable, and the tables
    // get the full height instead of a quarter of it. The pane background is set
    // here, rather than left to the style, so that it and the table headers are
    // the same colour by construction (the style shades the native pane
    // differently from any palette role).
    auto* tabs = new QTabWidget(detail);
    tabs->setStyleSheet(QStringLiteral("QTabWidget::pane { background: palette(window);"
                                       " border: 1px solid palette(mid); }"));

    // Info tab: the description, then identity, origin, needs, location, author.
    auto* info_page = new QWidget(tabs);
    auto* info_lay  = new QVBoxLayout(info_page);
    info_lay->setContentsMargins(10, 10, 10, 10);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    const auto make_value = [info_page] {
        auto* label = new QLabel(info_page);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
        label->setWordWrap(true);
        return label;
    };

    // The description leads the tab: it answers "what is this plugin" before the
    // identifiers do, which is why it is no longer a group of its own.
    data->desc_label    = make_value();
    data->id_label      = make_value();
    data->version_label = make_value();
    data->scope_label   = make_value();
    data->dep_label     = make_value();
    data->uuid_label    = make_value();
    data->path_label    = make_value();
    data->built_label   = make_value();
    data->email_label   = make_value();
    data->repo_label    = make_value();

    // Identifiers and paths read better in a monospaced font.
    QFont mono = data->uuid_label->font();
    mono.setFamilies({ QStringLiteral("monospace"), QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono") });
    data->uuid_label->setFont(mono);
    data->path_label->setFont(mono);

    form->addRow(translate("appfw", "Description"), data->desc_label);
    form->addRow(translate("appfw", "Identity"), data->id_label);
    form->addRow(translate("appfw", "Version"), data->version_label);
    form->addRow(translate("appfw", "Source"), data->scope_label);
    form->addRow(translate("appfw", "Dependencies"), data->dep_label);
    form->addRow(QStringLiteral("UUID"), data->uuid_label);
    form->addRow(translate("appfw", "Library path"), data->path_label);
    form->addRow(translate("appfw", "Built against"), data->built_label);
    form->addRow(translate("appfw", "Email"), data->email_label);
    form->addRow(translate("appfw", "Repository"), data->repo_label);

    // The row carries the URL, so a click opens the browser just like the former
    // "open repository" button did.
    data->repo_label->setOpenExternalLinks(true);
    info_lay->addLayout(form);
    info_lay->addStretch();
    tabs->addTab(info_page, translate("appfw", "Details"));

    // Commands tab: what the plugin adds to the command registry.
    auto* cmd_page = new QWidget(tabs);
    auto* cmd_lay  = new QVBoxLayout(cmd_page);
    cmd_lay->setContentsMargins(6, 6, 6, 6);
    data->cmd_table = new QTableWidget(0, 3, cmd_page);
    data->cmd_table->setHorizontalHeaderLabels({ translate("appfw", "Commands"), translate("appfw", "Group"), translate("appfw", "Description") });
    data->cmd_table->horizontalHeader()->setStretchLastSection(true);
    data->cmd_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    data->cmd_table->setSelectionMode(QAbstractItemView::SingleSelection);
    data->cmd_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    data->cmd_table->setMinimumHeight(120);
    detail::blendIntoSurface(data->cmd_table);
    cmd_lay->addWidget(data->cmd_table, 1);
    tabs->addTab(cmd_page, translate("appfw", "Commands"));

    // Config tab: the items the plugin registered with the host.
    auto* cfg_page = new QWidget(tabs);
    auto* cfg_lay  = new QVBoxLayout(cfg_page);
    cfg_lay->setContentsMargins(6, 6, 6, 6);
    data->cfg_table = new QTableWidget(0, 3, cfg_page);
    data->cfg_table->setHorizontalHeaderLabels({ translate("appfw", "Key"), translate("appfw", "Label"), translate("appfw", "Description") });
    data->cfg_table->horizontalHeader()->setStretchLastSection(true);
    data->cfg_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    data->cfg_table->setSelectionMode(QAbstractItemView::SingleSelection);
    data->cfg_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    data->cfg_table->setMinimumHeight(120);
    detail::blendIntoSurface(data->cfg_table);
    cfg_lay->addWidget(data->cfg_table, 1);
    tabs->addTab(cfg_page, translate("appfw", "Configuration"));

    detail_lay->addWidget(tabs, 1);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({ 300, 620 });

    // Bottom row: feedback on the left, the dialog's commands on the right.
    auto* bottom_lay = new QHBoxLayout();
    bottom_lay->setSpacing(8);

    data->message_label = new QLabel(root);
    data->message_label->setWordWrap(true);
    data->message_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bottom_lay->addWidget(data->message_label, 1);

    auto* refresh_btn = new QPushButton(translate("appfw", "Refresh"), root);
    auto* close_btn   = new QPushButton(translate("appfw", "Close"), root);
    refresh_btn->setToolTip(translate("appfw", "Scan the built-in plugin directory and the registered locations again."));
    bottom_lay->addWidget(refresh_btn);
    bottom_lay->addWidget(close_btn);
    outer->addLayout(bottom_lay);

    QObject::connect(data->filter, &QLineEdit::textChanged, root, [this] { refresh(); });
    QObject::connect(data->load_btn, &QPushButton::clicked, root, [this] { loadPlugin(); });
    QObject::connect(user_library, &QAction::triggered, root, [this] { installPlugin(vn::appfw::PluginScope::User, false); });
    QObject::connect(user_directory, &QAction::triggered, root, [this] { installPlugin(vn::appfw::PluginScope::User, true); });
    QObject::connect(all_users_library, &QAction::triggered, root, [this] { installPlugin(vn::appfw::PluginScope::AllUsers, false); });
    QObject::connect(all_users_dir, &QAction::triggered, root, [this] { installPlugin(vn::appfw::PluginScope::AllUsers, true); });
    QObject::connect(data->toggle_btn, &QPushButton::clicked, root, [this] { togglePluginEnabled(); });
    QObject::connect(data->uninstall_btn, &QPushButton::clicked, root, [this] { uninstallSelectedPlugin(); });
    QObject::connect(refresh_btn, &QPushButton::clicked, root, [this] { rescanAndRefresh(); });
    QObject::connect(close_btn, &QPushButton::clicked, root, [root] { root->close(); });

    QObject::connect(data->list, &QListWidget::currentItemChanged, root, [this](QListWidgetItem* item, QListWidgetItem*) {
        showDetail(item ? Convert::fromQString(item->data(Qt::UserRole).toString()) : vn::String{});
    });

    // Right-click menu: the same actions as the detail page, plus the two that
    // need no selection (bring a plugin in / rescan).
    QObject::connect(data->list, &QListWidget::customContextMenuRequested, root, [this](const QPoint& pos) {
        auto* data = dptr();
        auto* item = data->list->itemAt(pos);

        const String selected     = item ? Convert::fromQString(item->data(Qt::UserRole).toString()) : String{};
        // The list and the registrations of the last refresh: the menu describes what is on screen.
        const auto& entries       = data->entries;
        const auto& registrations = data->registrations;
        const auto* entry         = findEntry(entries, selected);

        // Same rule as the buttons: only offer the actions that can take effect.
        const bool toggleable = entry != nullptr && entry->scope != vn::appfw::PluginScope::BuiltIn &&
                                entry->state != vn::appfw::PluginState::SkippedByHost && entry->state != vn::appfw::PluginState::Shadowed &&
                                entry->state != vn::appfw::PluginState::Unavailable;
        const auto* registration = entry != nullptr ? findRegistration(registrations, entry->path) : nullptr;
        const bool  preference_disabled =
            entry != nullptr && (entry->state == vn::appfw::PluginState::DisabledByUser || entry->state == vn::appfw::PluginState::DisabledByPolicy);

        QMenu    menu(data->list);
        QAction* view_action = menu.addAction(translate("appfw", "View details"));
        view_action->setEnabled(entry != nullptr);
        QAction* toggle_action = menu.addAction(!preference_disabled ? translate("appfw", "Disable the plugin (takes effect after a restart)")
                                                                     : translate("appfw", "Enable the plugin (takes effect after a restart)"));
        toggle_action->setVisible(toggleable);
        QAction* uninstall_action = menu.addAction(translate("appfw", "Uninstall the plugin (removes it and its registration, effective after a restart)"));
        uninstall_action->setVisible(registration != nullptr);
        QAction* copy_path_action = menu.addAction(translate("appfw", "Copy the library path"));
        copy_path_action->setVisible(entry != nullptr && !entry->path.empty());
        menu.addSeparator();
        QAction* load_action    = menu.addAction(translate("appfw", "Load a plugin…"));
        auto*    install_sub    = menu.addMenu(translate("appfw", "Install a plugin"));
        auto*    install_user   = install_sub->addMenu(translate("appfw", "Current user only"));
        QAction* user_library   = install_user->addAction(translate("appfw", "A plugin library…"));
        QAction* user_directory = install_user->addAction(translate("appfw", "A plugin directory…"));
        auto*    install_all    = install_sub->addMenu(translate("appfw", "All users"));
        QAction* all_library    = install_all->addAction(translate("appfw", "A plugin library…"));
        QAction* all_directory  = install_all->addAction(translate("appfw", "A plugin directory…"));
        QAction* refresh_action = menu.addAction(translate("appfw", "Refresh"));
        QAction* chosen         = menu.exec(data->list->viewport()->mapToGlobal(pos));

        if (chosen == view_action) {
            if (item) {
                data->list->setCurrentItem(item);
            }
            showDetail(selected);
        }
        else if (chosen == toggle_action) {
            if (item) {
                data->list->setCurrentItem(item);
            }
            togglePluginEnabled();
        }
        else if (chosen == uninstall_action) {
            uninstallSelectedPlugin();
        }
        else if (chosen == copy_path_action && entry != nullptr) {
            QGuiApplication::clipboard()->setText(QString::fromUtf8(entry->path.u8string().c_str()));
            data->message_label->setText(translate("appfw", "Library path copied."));
        }
        else if (chosen == load_action) {
            loadPlugin();
        }
        else if (chosen == user_library) {
            installPlugin(vn::appfw::PluginScope::User, false);
        }
        else if (chosen == user_directory) {
            installPlugin(vn::appfw::PluginScope::User, true);
        }
        else if (chosen == all_library) {
            installPlugin(vn::appfw::PluginScope::AllUsers, false);
        }
        else if (chosen == all_directory) {
            installPlugin(vn::appfw::PluginScope::AllUsers, true);
        }
        else if (chosen == refresh_action) {
            rescanAndRefresh();
        }
    });

    refresh();
}

PluginManagerDialog::~PluginManagerDialog()
{
    // d is released by UIElement
}

void PluginManagerDialog::loadPlugin()
{
    auto* data = dptr();
    if (!data->manager) {
        return;
    }
    const QString file = QFileDialog::getOpenFileName(nullptr,
                                                      translate("appfw", "Choose a plugin library"),
                                                      QString(),
                                                      translate("appfw", "Plugin libraries (*.dll *.so *.dylib)"));
    if (file.isEmpty()) {
        return;
    }

    // Report the outcome: the list only shows the state, and a plugin can be
    // refused (disabled, skipped, not a Vine plugin).
    if (data->manager->load(Convert::fromQString(file)) != nullptr) {
        data->message_label->setText(translate("appfw", "Loaded and running."));
    }
    else {
        data->message_label->setText(
            translate("appfw", "Load failed: it is not a valid Vine plugin, or it is disabled or skipped by the application - see the log."));
    }
    refresh();
}

void PluginManagerDialog::refresh()
{
    auto* data = dptr();

    const String  prev   = data->list->currentItem() ? Convert::fromQString(data->list->currentItem()->data(Qt::UserRole).toString()) : String{};
    const QString filter = data->filter != nullptr ? data->filter->text().trimmed() : QString();

    data->list->blockSignals(true);
    data->list->clear();

    int select_row = -1;
    if (data->manager) {
        // One query for the list and one for the registrations: the rows, the detail page and the actions all read these
        // two members until the next refresh.
        data->entries       = data->manager->pluginEntries();
        data->registrations = data->manager->pluginRegistrations();

        // Discovery, not loading: plugins that are disabled, skipped by the host,
        // shadowed by a higher-precedence copy or unusable are listed as well, with
        // their metadata, so they can be inspected here instead of being invisible.
        for (const auto& entry : data->entries) {
            const String  plugin_name = entry.info.name;
            const QString name        = Convert::toQString(plugin_name);
            const QString display     = entry.info.display_name.empty() ? name : Convert::toQString(entry.info.display_name);

            // A winning plugin is keyed by name; a shadowed copy or an unusable library by its path, because several
            // rows can share one name.
            const bool   exact_row = entry.state == vn::appfw::PluginState::Shadowed || entry.state == vn::appfw::PluginState::Unavailable;
            const String key       = exact_row ? String(entry.path.u8string()) : plugin_name;
            const QString key_text = Convert::toQString(key);

            // The filter matches what the eye can see: name, display name, vendor
            // and description.
            QString    haystack = display + QLatin1Char(' ') + name + QLatin1Char(' ') + Convert::toQString(entry.info.vendor) + QLatin1Char(' ') +
                                  Convert::toQString(entry.info.description);
            const bool matches = filter.isEmpty() || haystack.toLower().contains(filter.toLower());

            auto* item = new QListWidgetItem(data->list);
            item->setData(Qt::UserRole, key_text);
            item->setIcon(QIcon(data->iconFor(entry.info.icon, 20)));

            QString text = display;
            if (!entry.info.version.empty()) {
                text += QStringLiteral("  ") + Convert::toQString(entry.info.version);
            }
            text += QStringLiteral("  ·  ") + stateLabel(&entry);
            item->setText(text);

            QString tooltip = display + translate("appfw", " (") + name + translate("appfw", ")");
            if (!entry.info.vendor.empty()) {
                tooltip += QLatin1Char('\n') + translate("appfw", "Vendor: ") + Convert::toQString(entry.info.vendor);
            }
            tooltip += QLatin1Char('\n') + translate("appfw", "Source: ") + scopeLabel(entry.scope);
            tooltip += entry.domain == vn::appfw::PluginDomain::Product
                           ? translate("appfw", " (product ") + Convert::toQString(entry.product_id) + translate("appfw", ")")
                           : translate("appfw", " (shared)");
            tooltip += QLatin1Char('\n') + translate("appfw", "State: ") + stateExplanation(&entry);
            item->setToolTip(tooltip);

            // Not running for a reason that is not the user's choice: say so dimly.
            if (entry.state != vn::appfw::PluginState::Loaded && entry.state != vn::appfw::PluginState::Discovered) {
                greyOut(item);
            }

            item->setHidden(!matches);
            if (matches && key == prev) {
                select_row = data->list->count() - 1;
            }
        }
    }
    else {
        // No manager: nothing to show, and the caches from the previous refresh must not outlive it.
        data->entries.clear();
        data->registrations.clear();
    }
    data->list->blockSignals(false);

    // Keep the selection on a row the filter still shows; otherwise take the first
    // visible one, so a filtered list never leaves the detail page on a stale plugin.
    if (select_row < 0) {
        for (int row = 0; row < data->list->count(); ++row) {
            if (!data->list->item(row)->isHidden()) {
                select_row = row;
                break;
            }
        }
    }

    if (select_row >= 0) {
        data->list->setCurrentRow(select_row);
    }
    else {
        showDetail({});
    }
}

void PluginManagerDialog::rescanAndRefresh()
{
    auto* data = dptr();
    if (data->manager) {
        // "Refresh" means what it says: the locations are walked again, so a registration file added or removed (or a
        // library copied next to the others) shows up without a restart. Loading still happens at the next start - a
        // scan never loads anything (see PluginManager::rescan()).
        data->manager->rescan();
    }
    refresh();
}

void PluginManagerDialog::installPlugin(vn::appfw::PluginScope scope, bool directory)
{
    auto* data = dptr();
    if (!data->manager) {
        return;
    }

    // The location may be a plugin library or the directory that holds one, anywhere on disk; one native picker
    // cannot return both, so the caller chooses which one it is. The plugin is copied into the plugin root the
    // scope names, so it takes effect at the next start and nothing is loaded here.
    const QString file = directory ? QFileDialog::getExistingDirectory(nullptr, translate("appfw", "Choose a plugin directory"))
                                   : QFileDialog::getOpenFileName(nullptr,
                                                                  translate("appfw", "Choose a plugin library"),
                                                                  QString(),
                                                                  translate("appfw", "Plugin libraries (*.dll *.so *.dylib)"));
    if (file.isEmpty()) {
        return;
    }

    const String path = Convert::fromQString(file);
    const vn::appfw::PluginInstallResult result = data->manager->installPlugin(path, scope);
    if (result.isInstalled()) {
        data->message_label->setText(translate("appfw", "Installed (") + scopeLabel(scope) + translate("appfw", "); ") + file +
                                     translate("appfw", ", it is copied into your plugin directory and loaded after a restart."));
    }
    else {
        QString message;
        switch (result.refusal()) {
        case vn::appfw::PluginInstallRefusal::RootNotWritable:
            message = scope == vn::appfw::PluginScope::AllUsers
                          ? translate("appfw", "Installing for all users failed: administrator rights are required; use \"current user only\" instead.")
                          : translate("appfw", "Install failed: the plugin directory is not writable.");
            break;
        case vn::appfw::PluginInstallRefusal::BundleBusy:
            message = translate("appfw", "Install failed: the plugin is in use; restart the application and try again.");
            break;
        case vn::appfw::PluginInstallRefusal::NotOnePlugin:
            message = translate("appfw", "Install failed: the location must hold exactly one plugin library.");
            break;
        case vn::appfw::PluginInstallRefusal::UnusablePlugin:
            message = translate("appfw", "Install failed: the library is not a usable Vine plugin for this application.");
            break;
        case vn::appfw::PluginInstallRefusal::InvalidSource:
            message = translate("appfw", "Install failed: the selected location does not exist.");
            break;
        case vn::appfw::PluginInstallRefusal::InvalidId:
            message = translate("appfw", "Install failed: the plugin's name cannot be used as a file name.");
            break;
        case vn::appfw::PluginInstallRefusal::ScopeRefused:
            message = translate("appfw", "Install failed: a plugin that ships with the application cannot be installed.");
            break;
        case vn::appfw::PluginInstallRefusal::NoProductRoot:
            message = translate("appfw", "Install failed: this application has no product id to install a product plugin into.");
            break;
        case vn::appfw::PluginInstallRefusal::WriteFailed:
        case vn::appfw::PluginInstallRefusal::None:
            message = translate("appfw", "Install failed: the plugin files or the registration could not be written.");
            break;
        }
        data->message_label->setText(message + QLatin1Char(' ') + file);
    }
    rescanAndRefresh();
}

void PluginManagerDialog::uninstallSelectedPlugin()
{
    auto* data = dptr();
    if (!data->manager || !data->list->currentItem()) {
        return;
    }

    const String name    = Convert::fromQString(data->list->currentItem()->data(Qt::UserRole).toString());
    const auto&  entries = data->entries;
    const auto*  entry   = findEntry(entries, name);
    if (entry == nullptr) {
        return;
    }

    // Only a registered plugin can be uninstalled: what ships with the
    // application is removed by the application, not by the user. The
    // registrations come from the same refresh as the entry.
    const auto& registrations = data->registrations;
    const auto* registration  = findRegistration(registrations, entry->path);
    if (registration == nullptr) {
        data->message_label->setText(translate("appfw", "This plugin ships with the application and cannot be uninstalled."));
        return;
    }

    // Uninstalling takes effect at the next start; a running plugin keeps running until then (see
    // PluginManager::uninstallPlugin). The domain comes from the registration: a product registration lives in its
    // own root.
    const vn::appfw::PluginUninstallResult result =
        data->manager->uninstallPlugin(registration->id, registration->scope, registration->domain);
    if (result.isRemoved()) {
        data->message_label->setText(translate("appfw", "Uninstalled (") + scopeLabel(registration->scope) +
                                     translate("appfw", "); it is not loaded after a restart."));
    }
    else if (result.refusal() == vn::appfw::PluginUninstallRefusal::NotFound) {
        data->message_label->setText(translate("appfw", "Uninstalling failed: the registration no longer exists."));
    }
    else {
        data->message_label->setText(translate("appfw", "Uninstalling failed: the registration file is not writable."));
    }
    rescanAndRefresh();
}

void PluginManagerDialog::togglePluginEnabled()
{
    auto* data = dptr();
    if (!data->manager || !data->list->currentItem()) {
        return;
    }

    const String name    = Convert::fromQString(data->list->currentItem()->data(Qt::UserRole).toString());
    const auto&  entries = data->entries;
    const auto*  entry   = findEntry(entries, name);
    if (entry == nullptr) {
        return;
    }

    // Enabling and disabling are persisted preferences, not runtime loads: the
    // running state is untouched and the change applies at the next start. The dialog
    // speaks for THIS product: a shared plugin disabled here still loads in the other
    // one (see PluginManager::setPluginEnabledForProduct).
    const bool preference_disabled =
        entry->state == vn::appfw::PluginState::DisabledByUser || entry->state == vn::appfw::PluginState::DisabledByPolicy;
    if (data->manager->setPluginEnabledForProduct(entry->info.name, preference_disabled)) {
        data->message_label->setText(preference_disabled ? translate("appfw", "Enabled; it takes effect after a restart.")
                                                         : translate("appfw", "Disabled for this product; it takes effect after a restart."));
    }
    else {
        data->message_label->setText(
            entry->scope == vn::appfw::PluginScope::BuiltIn
                ? translate("appfw", "A plugin that ships with the application cannot be disabled; whether it is shipped is up to the application.")
                : translate("appfw", "This plugin is disabled for every product; it cannot be enabled for this product alone."));
    }
    refresh();
    showDetail(name);
}

void PluginManagerDialog::showDetail(const vn::String& name)
{
    auto* data = dptr();
    if (name.empty() || !data->manager) {
        data->stack->setCurrentIndex(0);
        data->toggle_btn->setVisible(false);
        data->uninstall_btn->setVisible(false);
        data->current_repo.clear();
        return;
    }

    const auto& entries = data->entries;
    const auto* entry   = findEntry(entries, name);

    // The row key may be a library path (a shadowed copy); the plugin name is what commands and configuration are
    // attributed to.
    const String plugin_name = entry != nullptr ? entry->info.name : name;

    // The entry and its registration come from the same refresh; both are read when the list is built.
    const auto& registrations = data->registrations;
    const auto* registration  = entry != nullptr ? findRegistration(registrations, entry->path) : nullptr;

    const QString id      = Convert::toQString(plugin_name);
    const QString display = entry != nullptr && !entry->info.display_name.empty() ? Convert::toQString(entry->info.display_name) : id;

    // Header: icon, title, identity, vendor contact and state badge.
    data->icon_label->setPixmap(data->iconFor(entry != nullptr ? entry->info.icon : vn::String{}, 56));
    data->title_label->setText(display);

    QString subtitle = id;
    if (entry != nullptr && !entry->info.version.empty()) {
        subtitle += QStringLiteral("  ·  v") + Convert::toQString(entry->info.version);
    }
    data->subtitle_label->setText(subtitle);

    // Vendor and mail address as one clickable line; both are optional.
    QString    meta;
    const auto append_meta = [&meta](const QString& text) {
        if (text.isEmpty()) {
            return;
        }
        if (!meta.isEmpty()) {
            meta += QStringLiteral("  ·  ");
        }
        meta += text;
    };
    if (entry != nullptr) {
        append_meta(Convert::toQString(entry->info.vendor));
        if (!entry->info.email.empty()) {
            const QString mail = Convert::toQString(entry->info.email).toHtmlEscaped();
            append_meta(QStringLiteral("<a href=\"mailto:%1\">%1</a>").arg(mail));
        }
    }
    data->meta_label->setText(meta);
    data->meta_label->setVisible(!meta.isEmpty());

    data->status_badge->setText(stateLabel(entry));
    data->status_badge->setStyleSheet(badgeStyle(entry));
    data->status_label->setText(stateExplanation(entry));

    // Actions: only the ones that can take effect are offered.
    const bool toggleable = entry != nullptr && entry->scope != vn::appfw::PluginScope::BuiltIn &&
                            entry->state != vn::appfw::PluginState::SkippedByHost && entry->state != vn::appfw::PluginState::Shadowed &&
                            entry->state != vn::appfw::PluginState::Unavailable;
    data->toggle_btn->setVisible(toggleable);
    if (toggleable) {
        const bool preference_disabled =
            entry->state == vn::appfw::PluginState::DisabledByUser || entry->state == vn::appfw::PluginState::DisabledByPolicy;
        data->toggle_btn->setText(preference_disabled ? translate("appfw", "Enable the plugin (takes effect after a restart)")
                                                      : translate("appfw", "Disable the plugin for this product (takes effect after a restart)"));
    }

    data->uninstall_btn->setVisible(registration != nullptr);
    if (registration != nullptr) {
        data->uninstall_btn->setText(translate("appfw", "Uninstall the plugin (") + scopeLabel(registration->scope) + translate("appfw", ")"));
    }

    data->current_repo = entry != nullptr && !entry->info.repo.empty() ? Convert::toQString(entry->info.repo) : QString();

    // Info tab: the description leads, then the metadata.
    data->desc_label->setText(entry != nullptr && !entry->info.description.empty() ? Convert::toQString(entry->info.description) : QStringLiteral("—"));
    const auto value = [](const vn::String& text) { return text.empty() ? QStringLiteral("—") : Convert::toQString(text); };

    data->id_label->setText(display == id ? id : display + translate("appfw", " (") + id + translate("appfw", ")"));
    data->version_label->setText(entry != nullptr ? value(entry->info.version) : QStringLiteral("—"));
    data->scope_label->setText(entry != nullptr
                                   ? scopeLabel(entry->scope) + (registration != nullptr ? translate("appfw", "  ·  can be uninstalled")
                                                                                         : translate("appfw", "  ·  cannot be disabled or uninstalled"))
                                   : QStringLiteral("—"));
    data->dep_label->setText(entry != nullptr ? joinStrings(entry->info.dependencies) : QStringLiteral("—"));
    data->uuid_label->setText(entry != nullptr && !entry->info.uuid.isNull() ? Convert::toQString(entry->info.uuid.toString()) : QStringLiteral("—"));
    data->path_label->setText(entry != nullptr && !entry->path.empty() ? QString::fromUtf8(entry->path.u8string().c_str()) : QStringLiteral("—"));
    data->path_label->setToolTip(data->path_label->text());
    // The version the library was built with (PluginAbi): a plugin compiled against
    // another framework build is usually the first thing to check when it misbehaves.
    data->built_label->setText(entry != nullptr ? value(entry->framework_version) : QStringLiteral("—"));
    data->built_label->setToolTip(translate("appfw", "Framework version this application was built with: %1").arg(QStringLiteral(VN_APPFW_VERSION)));
    data->email_label->setText(entry != nullptr && !entry->info.email.empty()
                                   ? QStringLiteral("<a href=\"mailto:%1\">%1</a>").arg(Convert::toQString(entry->info.email).toHtmlEscaped())
                                   : QStringLiteral("—"));
    data->repo_label->setText(!data->current_repo.isEmpty()
                                  ? QStringLiteral("<a href=\"%1\">%2</a>").arg(data->current_repo, data->current_repo.toHtmlEscaped())
                                  : QStringLiteral("—"));

    // Commands reported by the plugin.
    data->cmd_table->setRowCount(0);
    for (const auto& ci : data->manager->commandInfosForPlugin(plugin_name)) {
        const int row = data->cmd_table->rowCount();
        data->cmd_table->insertRow(row);
        data->cmd_table->setItem(row, 0, new QTableWidgetItem(Convert::toQString(ci.name)));
        data->cmd_table->setItem(row, 1, new QTableWidgetItem(Convert::toQString(ci.group)));
        data->cmd_table->setItem(row, 2, new QTableWidgetItem(Convert::toQString(ci.description)));
    }

    // Config items reported by the plugin.
    data->cfg_table->setRowCount(0);
    for (const auto* item : data->manager->configItemsForPlugin(plugin_name)) {
        if (item == nullptr) {
            continue;
        }
        const int row = data->cfg_table->rowCount();
        data->cfg_table->insertRow(row);
        data->cfg_table->setItem(row, 0, new QTableWidgetItem(Convert::toQString(item->key())));
        data->cfg_table->setItem(row, 1, new QTableWidgetItem(Convert::toQString(item->label())));
        data->cfg_table->setItem(row, 2, new QTableWidgetItem(Convert::toQString(item->description())));
    }

    data->stack->setCurrentIndex(1);
}

inline auto PluginManagerDialog::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto PluginManagerDialog::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

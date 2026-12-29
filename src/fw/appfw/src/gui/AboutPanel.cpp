#include <vine/appfw/gui/AboutPanel.hpp>

#include <QApplication>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/Signal.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/gui/GuiApplication.hpp>
#include <vine/appfw/gui/Icon.hpp>

#include "ControlData.hpp"
#include "Convert.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(AboutPanel, Control)

namespace
{

/// @brief Edge length of the logo in the identity row.
constexpr int kLogoSize = 48;

/**
 * @brief Style of a secondary line: follows the theme's mid colour instead of pinning one.
 */
QString secondaryStyle()
{
    return QStringLiteral("color: palette(mid);");
}

/**
 * @brief Whether the effective application theme is dark; false without a GUI application or a non-GUI host.
 */
bool isDarkTheme()
{
    if (const auto* app = obj_cast<GuiApplication>(Application::current()); app != nullptr) {
        return app->theme() == Theme::Dark;
    }
    return false;
}

/**
 * @brief Loads one path as an icon (file or Qt resource); empty or unreadable answers a null icon.
 */
Icon iconFromPath(const std::filesystem::path& path)
{
    if (path.empty()) {
        return {};
    }
    const std::u8string text = path.u8string();
    return Icon(String::fromUtf8(std::string_view(reinterpret_cast<const char*>(text.data()), text.size())));
}

/**
 * @brief Resolves the info's logo for the active theme, falling back to the primary mark and the window icon.
 *
 * @param info Identity carrying the primary logo and its optional dark-theme variant.
 * @return The icon to draw; a null icon when nothing resolves.
 */
Icon resolveLogo(const AppInfo& info)
{
    if (isDarkTheme() && !info.logo_dark.empty()) {
        Icon dark = iconFromPath(info.logo_dark);
        if (!dark.isNull()) {
            return dark;
        }
    }

    Icon primary = iconFromPath(info.logo);
    if (!primary.isNull()) {
        return primary;
    }

    if (qApp != nullptr && !qApp->windowIcon().isNull()) {
        return Icon(qApp->windowIcon());
    }

    return {};
}

} // namespace

struct AboutPanel::Impl : public ControlData {
    AppInfo info;

    /// Subscription to GuiApplication::theme_changed so the dark/light logo variant follows a live theme switch.
    vn::Connection theme_connection;

    QLabel*      logo_label        = nullptr;
    QLabel*      name_label        = nullptr;
    QLabel*      version_label     = nullptr;
    QLabel*      description_label = nullptr;
    QLabel*      copyright_label   = nullptr;
    QFrame*      rule              = nullptr;
    QFormLayout* rows              = nullptr;
    QVBoxLayout* links             = nullptr;
    QLabel*      credits           = nullptr;

    /**
     * @brief Drops everything that came from the previous info (facts, links, credits).
     */
    void clearDetails()
    {
        while (rows != nullptr && rows->rowCount() > 0) {
            rows->removeRow(0);
        }

        while (links != nullptr && links->count() > 0) {
            QLayoutItem* item = links->takeAt(0);
            delete item->widget();
            delete item;
        }

        if (credits != nullptr) {
            credits->clear();
            credits->hide();
        }
    }

    /**
     * @brief Pushes the current info into the widget tree.
     */
    void applyContent()
    {
        if (name_label != nullptr) {
            name_label->setText(Convert::toQString(info.name));
        }
        if (version_label != nullptr) {
            version_label->setText(Convert::toQString(info.version));
            version_label->setVisible(!info.version.empty());
        }
        if (description_label != nullptr) {
            description_label->setText(Convert::toQString(info.description));
            description_label->setVisible(!info.description.empty());
        }
        if (copyright_label != nullptr) {
            QString line = Convert::toQString(info.copyright);
            if (!info.license.empty()) {
                line = line.isEmpty() ? Convert::toQString(info.license)
                                      : line + QStringLiteral(" · ") + Convert::toQString(info.license);
            }
            copyright_label->setText(line);
            copyright_label->setVisible(!line.isEmpty());
        }
        if (logo_label != nullptr) {
            const Icon icon = resolveLogo(info);
            logo_label->setVisible(!icon.isNull());
            logo_label->setPixmap(icon.isNull() ? QPixmap() : icon.value().pixmap(kLogoSize, kLogoSize));
        }

        clearDetails();

        if (rows != nullptr) {
            for (const AppInfoRow& row : info.build_facts) {
                if (row.label.empty()) {
                    continue;
                }

                auto* label = new QLabel(Convert::toQString(row.label));
                label->setStyleSheet(secondaryStyle());

                auto* value = new QLabel(Convert::toQString(row.value));
                value->setTextInteractionFlags(Qt::TextSelectableByMouse);

                rows->addRow(label, value);
            }
        }

        if (links != nullptr) {
            for (const AppInfoLink& entry : info.links) {
                if (entry.text.empty() || entry.url.empty()) {
                    continue;
                }

                auto* link = new QLabel(QStringLiteral("<a href=\"%1\">%2</a>")
                                          .arg(Convert::toQString(entry.url).toHtmlEscaped(),
                                               Convert::toQString(entry.text).toHtmlEscaped()));
                link->setTextFormat(Qt::RichText);
                link->setOpenExternalLinks(true);
                link->setTextInteractionFlags(Qt::TextBrowserInteraction);

                links->addWidget(link);
            }
        }

        if (credits != nullptr) {
            credits->setText(Convert::toQString(info.credits));
            credits->setVisible(!info.credits.empty());
        }

        // The rule is the seam between "who this is" and "the details": without details it would float.
        if (rule != nullptr) {
            const bool details = (rows != nullptr && rows->rowCount() > 0) || (links != nullptr && links->count() > 0)
                              || (credits != nullptr && credits->isVisible());
            rule->setVisible(details);
        }
    }
};

AboutPanel::AboutPanel()
  : Control(new Impl(), new QWidget())
{
    auto* root = impl<QWidget>();
    auto* data = dptr();

    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(12);

    auto* identity = new QHBoxLayout();
    identity->setSpacing(16);

    data->logo_label = new QLabel(root);
    data->logo_label->setFixedSize(kLogoSize, kLogoSize);
    data->logo_label->setScaledContents(true);
    identity->addWidget(data->logo_label, 0, Qt::AlignTop);

    auto* titles = new QVBoxLayout();
    titles->setSpacing(4);

    auto* name_row = new QHBoxLayout();
    name_row->setSpacing(10);

    data->name_label = new QLabel(root);
    QFont name_font  = data->name_label->font();
    name_font.setPointSizeF(name_font.pointSizeF() + 8.0);
    name_font.setWeight(QFont::DemiBold);
    data->name_label->setFont(name_font);

    data->version_label = new QLabel(root);
    data->version_label->setStyleSheet(secondaryStyle());
    data->version_label->setAlignment(Qt::AlignBottom);

    name_row->addWidget(data->name_label);
    name_row->addWidget(data->version_label);
    name_row->addStretch(1);

    data->description_label = new QLabel(root);
    data->description_label->setWordWrap(true);

    titles->addLayout(name_row);
    titles->addWidget(data->description_label);
    titles->addStretch(1);

    identity->addLayout(titles, 1);
    layout->addLayout(identity);

    data->rule = new QFrame(root);
    data->rule->setFixedHeight(1);
    data->rule->setFrameShape(QFrame::NoFrame);
    data->rule->setAttribute(Qt::WA_StyledBackground, true);
    data->rule->setStyleSheet(QStringLiteral("background-color: palette(mid);"));
    layout->addWidget(data->rule);

    auto* rows_host = new QWidget(root);
    data->rows      = new QFormLayout(rows_host);
    data->rows->setContentsMargins(0, 0, 0, 0);
    data->rows->setHorizontalSpacing(16);
    data->rows->setVerticalSpacing(6);
    data->rows->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    layout->addWidget(rows_host);

    auto* links_host = new QWidget(root);
    data->links      = new QVBoxLayout(links_host);
    data->links->setContentsMargins(0, 0, 0, 0);
    data->links->setSpacing(4);
    layout->addWidget(links_host);

    data->credits = new QLabel(root);
    data->credits->setTextFormat(Qt::PlainText);
    data->credits->setWordWrap(true);
    data->credits->setTextInteractionFlags(Qt::TextSelectableByMouse);
    data->credits->setStyleSheet(secondaryStyle());
    QFont credits_font = data->credits->font();
    credits_font.setStyleHint(QFont::Monospace);
    credits_font.setFamily(QStringLiteral("monospace"));
    credits_font.setPointSizeF(credits_font.pointSizeF() - 0.5);
    data->credits->setFont(credits_font);
    data->credits->hide();
    layout->addWidget(data->credits);

    layout->addStretch(1);

    data->copyright_label = new QLabel(root);
    data->copyright_label->setStyleSheet(secondaryStyle());
    layout->addWidget(data->copyright_label);

    // The panel shows the application's own identity unless a host says otherwise, and follows a theme switch so the
    // dark/light mark variant stays current while the page is open.
    if (auto* app = Application::current(); app != nullptr) {
        data->info = app->appInfo();
    }
    if (auto* app = obj_cast<GuiApplication>(Application::current()); app != nullptr) {
        // The native widget can die before this wrapper when a host re-parents it (BackstagePage::setBody() sets
        // owns_impl false); the callback must then do nothing instead of touching deleted labels.
        data->theme_connection = app->theme_changed.connect([this](Theme) {
            if (impl<QWidget>() != nullptr) {
                dptr()->applyContent();
            }
        });
    }

    data->applyContent();
}

AboutPanel::~AboutPanel()
{
    // The widgets are the panel's own children; cancel the theme subscription before the panel's members go away.
    dptr()->theme_connection.disconnect();
}

void AboutPanel::setAppInfo(const AppInfo& info)
{
    dptr()->info = info;
    dptr()->applyContent();
}

const AppInfo& AboutPanel::appInfo() const
{
    return dptr()->info;
}

inline auto AboutPanel::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto AboutPanel::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END

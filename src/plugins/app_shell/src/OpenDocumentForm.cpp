#include "OpenDocumentForm.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QDialog>
#include <QFileDialog>
#include <QString>
#include <QStringList>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

namespace vn::app_shell
{

namespace
{

/**
 * @brief Converts a framework UTF-8 string to Qt text.
 *
 * @param text Framework string.
 * @return The same text as a QString.
 */
QString toQString(const String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/**
 * @brief Converts Qt text to a framework UTF-8 string.
 *
 * @param text Qt string.
 * @return The same text as a String.
 */
String fromQString(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

/**
 * @brief Resolves the widget that owns the dialog: the current main window, or null when there is none.
 *
 * @return Parent widget for the QFileDialog, or nullptr.
 */
QWidget* dialogParent()
{
    auto* window = vn::appfw::gui::MainWindow::current();
    return window != nullptr ? window->impl<QWidget>() : nullptr;
}

/**
 * @brief The file picker's named type list: one group per readable format with a file suffix, plus "All files".
 *
 * @details The list is read once while the form is built, so it describes the registry as it is now - the same rule
 *          the Open page follows when it rebuilds from `types_changed`. No readable file format leaves the list empty,
 *          which hands the dialog its own all-files default instead of a lone "All files" group.
 *
 * @param documents Document type registry the open flow reads.
 * @return The Qt name filters, most preferred first; empty when no readable format declares a file suffix.
 */
QStringList openNameFilters(const vn::appfw::DocumentManager& documents)
{
    QStringList filters;
    for (const vn::appfw::UserIO::FileFilter& group : vn::appfw::DocumentFileFlow::openFilters(documents)) {
        const String text = vn::appfw::UserIO::filterGroupText(group);
        if (!text.empty()) {
            filters.append(toQString(text));
        }
    }
    if (filters.isEmpty()) {
        return filters;
    }
    filters.append(toQString(vn::appfw::translate("app_shell", "All files (*)")));
    return filters;
}

} // namespace

VN_OBJECT_META_IMPL(OpenDocumentForm, vn::appfw::gui::CommandInputForm)

struct OpenDocumentForm::Impl {
    AnswerHandler handler; ///< Whoever waits for this form's one answer.
};

OpenDocumentForm::OpenDocumentForm(vn::appfw::DocumentManager& documents, const vn::String& title)
  : CommandInputForm(new QFileDialog(dialogParent()))
  , d(std::make_unique<Impl>())
{
    auto* dialog = impl<QFileDialog>();
    dialog->setWindowTitle(toQString(title.empty() ? vn::appfw::translate("app_shell", "Open a document") : title));
    dialog->setAcceptMode(QFileDialog::AcceptOpen);
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setViewMode(QFileDialog::Detail);
    if (const QStringList filters = openNameFilters(documents); !filters.isEmpty()) {
        dialog->setNameFilters(filters);
    }

    // ONE answer, on the one signal a dialog ends with: Accept with a chosen file sends its canonical `file:` source
    // text; Cancel, Escape and the close button answer nothing (the collector reads that as a cancellation).
    QObject::connect(dialog, &QDialog::finished, dialog, [this](int result) {
        Impl*         data    = d.get();
        AnswerHandler handler = std::exchange(data->handler, AnswerHandler{});
        std::optional<vn::appfw::CommandArguments> answer;
        if (result == QDialog::Accepted) {
            const QStringList chosen = impl<QFileDialog>()->selectedFiles();
            if (!chosen.isEmpty()) {
                const std::filesystem::path path(fromQString(chosen.front()).as_std_u8str());
                std::vector<vn::String>    tokens{ vn::String(u8"--input"),
                                                   vn::appfw::sourceText(vn::appfw::fileSource(path)) };
                answer = vn::appfw::CommandArguments(std::move(tokens));
            }
        }
        if (handler) {
            handler(std::move(answer));
        }
    });
}

OpenDocumentForm::~OpenDocumentForm() = default;

void OpenDocumentForm::askModeless(AnswerHandler handler)
{
    d->handler = std::move(handler);
    show();
}

} // namespace vn::app_shell

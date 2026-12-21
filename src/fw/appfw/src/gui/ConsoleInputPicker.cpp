#include "ConsoleInputPicker.hpp"

#include <cstddef>
#include <utility>

#include <QAction>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QStringList>
#include <QStyle>
#include <QWidget>

#include "ConsoleInputLine.hpp"
#include "Convert.hpp"
#include "GuiText.hpp"

VN_APPFWGUI_NS_BEGIN

ConsoleInputPicker::ConsoleInputPicker(ConsoleInputLine* input, ReportFn report)
  : input_(input)
  , report_(std::move(report))
{}

void ConsoleInputPicker::setAction(const ConsoleInputAction& action)
{
    action_ = action;

    if (button_ != nullptr) {
        input_->removeAction(button_);
        button_->deleteLater();
        button_ = nullptr;
    }
    input_->on_browse = nullptr;

    if (action_.kind == ConsoleInputKind::None) {
        return;
    }

    const bool directory = action_.kind == ConsoleInputKind::Directory || action_.kind == ConsoleInputKind::Directories;
    const bool saving    = action_.kind == ConsoleInputKind::SaveFile;

    // The icon comes from the style rather than from a resource: appfw ships no icon files, and a standard icon follows
    // the platform and its palette for free.
    const QStyle::StandardPixmap pick_icon =
        directory ? QStyle::SP_DirOpenIcon : saving ? QStyle::SP_DialogSaveButton : QStyle::SP_FileIcon;
    button_ = new QAction(input_->style()->standardIcon(pick_icon), QString(), input_);
    button_->setToolTip(Convert::toQString(action_.tooltip));
    QObject::connect(button_, &QAction::triggered, input_, [this] { open(); });

    input_->addAction(button_, QLineEdit::TrailingPosition);
    input_->on_browse = [this] { open(); };
}

void ConsoleInputPicker::open()
{
    const ConsoleInputKind opened_for = action_.kind;
    if (opened_for == ConsoleInputKind::None) {
        return;
    }

    // Where to start: the input line already points at something (the suggestion), so use it - a directory directly, a
    // file through its folder.
    const QString   typed = input_->text();
    const QFileInfo typed_info(typed);
    QString         start = typed_info.isDir() ? typed : typed_info.absolutePath();
    if (start.isEmpty() || !QFileInfo::exists(start)) {
        start.clear();
    }

    const QString  filter = Convert::toQString(action_.filter);
    QWidget* const parent = input_->window();
    const QString  title  = opened_for == ConsoleInputKind::File        ? translate("appfw", "Choose a file")
                            : opened_for == ConsoleInputKind::Files     ? translate("appfw", "Choose files")
                            : opened_for == ConsoleInputKind::Directory ? translate("appfw", "Choose a directory")
                            : opened_for == ConsoleInputKind::SaveFile  ? translate("appfw", "Save file as")
                                                                        : translate("appfw", "Choose directories");
    QStringList    picked;

    switch (opened_for) {
    case ConsoleInputKind::File: picked.append(QFileDialog::getOpenFileName(parent, title, start, filter)); break;
    case ConsoleInputKind::SaveFile: picked.append(QFileDialog::getSaveFileName(parent, title, start, filter)); break;
    case ConsoleInputKind::Files: picked = QFileDialog::getOpenFileNames(parent, title, start, filter); break;
    case ConsoleInputKind::Directory: picked.append(QFileDialog::getExistingDirectory(parent, title, start)); break;
    case ConsoleInputKind::Directories:
    {
        // A native directory dialog cannot select several directories, so this one case has to be the Qt dialog; every
        // other case keeps the platform's own.
        QFileDialog dialog(parent, title, start);
        dialog.setFileMode(QFileDialog::Directory);
        dialog.setOption(QFileDialog::ShowDirsOnly, true);
        dialog.setOption(QFileDialog::DontUseNativeDialog, true);
        if (dialog.exec() != QDialog::Accepted) {
            break;
        }
        picked = dialog.selectedFiles();
        break;
    }
    case ConsoleInputKind::None: break;
    }

    // The dialog ran a nested event loop, and calls posted from other threads keep running inside it: the read may be
    // over by now (even replaced by an idle command line). "Is this still the kind I opened for?" is exactly the
    // question, and a stale answer is dropped rather than written into a line that no longer asks for it.
    if (action_.kind != opened_for) {
        return;
    }

    std::vector<String> paths;
    paths.reserve(static_cast<std::size_t>(picked.size()));
    for (const QString& one : picked) {
        if (one.isEmpty()) {
            continue;
        }

        // The dialog hands back '/' separated paths even on Windows (that is how Qt builds them): show them the way the
        // platform writes them, since this text is what the user sees in the console line. std::filesystem reads both.
        const String text = Convert::fromQString(QDir::toNativeSeparators(one));
        if (text.find(u8';') != String::npos) {
            // ';' separates the answers of a multiple read, so a path containing it cannot be expressed in that line:
            // say so instead of quietly writing a path that would be cut in half.
            report_(ConsoleMessageType::Warning,
                    vn::appfw::translate("appfw", "The path contains ';', which cannot be expressed on this line: ") + text);
            continue;
        }
        paths.push_back(text);
    }

    if (paths.empty()) {
        return;
    }

    const bool append = action_.kind == ConsoleInputKind::Files || action_.kind == ConsoleInputKind::Directories;
    insertPaths(paths, append);
    input_->setFocus();
}

void ConsoleInputPicker::insertPaths(const std::vector<String>& paths, bool append)
{
    String joined;
    for (const String& path : paths) {
        if (!joined.empty()) {
            joined += u8";";
        }
        joined += path;
    }

    // A multiple read appends: picking twice is "two paths", isomorphic to typing "a;b". A single read replaces, because
    // two paths are not something it accepts.
    const String existing = append ? Convert::fromQString(input_->text()).trimmed() : String();
    input_->setText(Convert::toQString(existing.empty() ? joined : existing + u8";" + joined));
}

VN_APPFWGUI_NS_END

#include "ConsoleInputPicker.hpp"

#include <cstddef>
#include <utility>

#include <QAction>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QStringList>
#include <QStyle>
#include <QWidget>

#include "ConsoleInputLine.hpp"
#include "Convert.hpp"
#include "FileDialogDirectory.hpp"
#include "GuiText.hpp"

VN_APPFWGUI_NS_BEGIN

ConsoleInputPicker::ConsoleInputPicker(ConsoleInputLine* input, ReportFn report)
  : input_(input)
  , report_(std::move(report))
{}

void ConsoleInputPicker::setAction(const ConsoleInputAction& action)
{
    ++action_generation_;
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
    const ConsoleInputKind opened_for        = action_.kind;
    const std::uint64_t    opened_generation = action_generation_;
    if (opened_for == ConsoleInputKind::None) {
        return;
    }

    // Where to start: the line's text, resolved through the product's last directory (a directory as it is typed, a
    // bare name in the place the user last picked) - the one rule every framework picker states.
    const QString start = fileDialogPathStart(input_->text());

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
    // over by now (even replaced by an idle command line, or by another read of the same kind). The generation, bumped
    // by every setAction(), answers "is this still the action I opened for?" exactly - comparing only the kind would let
    // a path picked for a finished read land in the next read of the same kind.
    if (action_generation_ != opened_generation) {
        return;
    }

    std::vector<String> paths;
    paths.reserve(static_cast<std::size_t>(picked.size()));
    for (const QString& one : picked) {
        if (one.isEmpty()) {
            continue;
        }

        // Remember where the user picked before the field takes the path: the next dialog (of any kind) opens there.
        // Several picks share one directory, so every call after the first states the directory already stored.
        rememberFileDialogPick(one);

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

    const bool append = opened_for == ConsoleInputKind::Files || opened_for == ConsoleInputKind::Directories;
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

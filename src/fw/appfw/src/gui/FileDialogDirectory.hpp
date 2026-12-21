#pragma once

#include <QString>

#include <vine/appfw/appfw_global.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Where a framework file dialog opens: the caller's suggestion resolved through the product's last directory.
 *
 * @details
 * - ONE RULE FOR EVERY PICKER (`G1`): the generated form's Browse button and the console input line's picker both
 *   resolve the path they open at here, so "the typed directory wins, a bare name lands where the user last picked"
 *   is stated once (see RecentDirectories::startPath()).
 * - A widget built outside an Application (a test, a tool) has no service: the suggestion is used as it stands.
 *
 * @param typed The text the picker's field already holds; may be empty.
 * @return The path the dialog opens at; empty for "the platform decides".
 */
QString fileDialogPathStart(const QString& typed);

/**
 * @brief Records what a file dialog returned as the product's last directory.
 *
 * @details
 * - The picker calls this with the chosen path (a file or a directory) before it writes the path back into its
 *   field, so the next dialog of any kind opens where this one ended (see RecentDirectories::remember()).
 *
 * @param picked The path the dialog returned; an empty text (cancelled) records nothing.
 */
void rememberFileDialogPick(const QString& picked);

VN_APPFWGUI_NS_END

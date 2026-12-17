/*
 * Xournal++
 *
 * Flat, searchable index of every command reachable from the main menu model.
 * Shared by the command palette and the keyboard shortcut sheet.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>
#include <vector>

#include <gtk/gtk.h>

#include "util/raii/GVariantSPtr.h"

namespace xoj::menu {

struct MenuCommand {
    std::string label;               ///< Mnemonic-free label, e.g. "Export as PDF"
    std::string path;                ///< Parent submenus, e.g. "File" or "View › Layout"
    std::string action;              ///< Prefixed action name, e.g. "win.export-as-pdf"
    xoj::util::GVariantSPtr target;  ///< Optional action target
    std::string detailedAction;      ///< g_action_print_detailed_name(action, target)
    size_t order = 0;                ///< Position in menu order
};

/// Walk the menu model (sections and submenus) and return every item that names an action.
std::vector<MenuCommand> collectMenuCommands(GMenuModel* model);

/// Accelerator keys of a detailed action as separate key caps, e.g. {"Ctrl", "Shift", "P"}. Empty when unbound.
std::vector<std::string> acceleratorKeys(GtkApplication* app, const std::string& detailedAction);

/// Split a GTK accelerator string ("<Ctrl><Shift>p") into human key caps.
std::vector<std::string> acceleratorToKeys(const char* accel);

/// Is the action present and enabled on the window (win.*) or application (app.*)?
bool isCommandEnabled(GtkWindow* window, const MenuCommand& cmd);

/// For stateful actions: is the command currently "checked" (boolean true, or radio state equal to target)?
bool isCommandChecked(GtkWindow* window, const MenuCommand& cmd);

/// Run the command on the window's action muxer.
void activateCommand(GtkWindow* window, const MenuCommand& cmd);

/// Builds a horizontal row of key-cap labels for the given keys.
GtkWidget* makeKeyCaps(const std::vector<std::string>& keys);

/// Case-insensitive fuzzy score of `query` against `text`. < 0 means no match; higher is better.
int fuzzyScore(const std::string& query, const std::string& text);

}  // namespace xoj::menu

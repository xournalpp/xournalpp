/*
 * Xournal++
 *
 * Ctrl+? keyboard shortcut sheet, generated from the live accelerators and the bare-key table.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>
#include <string>
#include <vector>

#include <gtk/gtk.h>

struct ShortcutRow {
    std::vector<std::string> keys;  ///< One key cap per entry
    std::string description;
};

struct ShortcutGroup {
    std::string title;
    std::vector<ShortcutRow> rows;
};

/// Everything the sheet shows: the shared key registry (bare keys, window accelerators, Esc) followed by one group per
/// top-level menu with the commands that have an accelerator. Rows without keys (unbound accelerators) are left out.
std::vector<ShortcutGroup> collectShortcutGroups(GtkApplication* app, GMenuModel* model);

class ShortcutSheet {
public:
    ShortcutSheet(GtkWindow* window, GtkWidget* anchor, std::function<GMenuModel*()> model,
                  std::function<void()> onClosed);
    ~ShortcutSheet();

    ShortcutSheet(const ShortcutSheet&) = delete;
    ShortcutSheet& operator=(const ShortcutSheet&) = delete;

    void open();
    [[nodiscard]] bool isOpen() const;

private:
    void rebuild();
    void refilter();

    GtkWindow* window;
    std::function<GMenuModel*()> model;
    std::function<void()> onClosed;

    GtkWidget* popover = nullptr;
    GtkWidget* entry = nullptr;
    GtkWidget* scroller = nullptr;
    GtkWidget* flow = nullptr;
};

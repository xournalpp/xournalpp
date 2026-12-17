/*
 * Xournal++
 *
 * Ctrl+K command palette: type to find and run any menu command.
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>
#include <vector>

#include <gtk/gtk.h>

#include "gui/menus/MenuIndex.h"

class CommandPalette {
public:
    /// @param anchor always-present widget (top centre of the content) the popover points at.
    /// @param onClosed called after the popover closes, e.g. to give focus back to the canvas.
    CommandPalette(GtkWindow* window, GtkWidget* anchor, std::function<GMenuModel*()> model,
                   std::function<void()> onClosed);
    ~CommandPalette();

    CommandPalette(const CommandPalette&) = delete;
    CommandPalette& operator=(const CommandPalette&) = delete;

    void open();
    [[nodiscard]] bool isOpen() const;

private:
    void rebuild();
    void refilter();
    void moveSelection(int delta);
    void activateRow(GtkListBoxRow* row);
    GtkListBoxRow* firstVisibleRow() const;

    GtkWindow* window;
    std::function<GMenuModel*()> model;
    std::function<void()> onClosed;

    GtkWidget* popover = nullptr;
    GtkWidget* entry = nullptr;
    GtkWidget* list = nullptr;
    GtkWidget* scroller = nullptr;
    GtkWidget* empty = nullptr;

    std::vector<xoj::menu::MenuCommand> commands;
    std::vector<int> scores;                          ///< parallel to commands; < 0 = filtered out
    const xoj::menu::MenuCommand* pending = nullptr;  ///< activated after popdown
    guint closedIdleId = 0;                           ///< idle source queued by the popover's "closed" signal
};

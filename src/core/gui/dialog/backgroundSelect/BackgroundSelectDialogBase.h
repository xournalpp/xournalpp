/*
 * Xournal++
 *
 * Base class for Background selection dialog: a header bar window with a grid of thumbnails
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <memory>
#include <vector>  // for vector

#include <adwaita.h>
#include <gtk/gtk.h>  // for GtkWidget, GtkWindow

#include "util/Util.h"  // for npos
#include "util/raii/GtkWindowUPtr.h"

class Document;
class Settings;
class BaseElementView;
class GladeSearchpath;

class BackgroundSelectDialogBase {
protected:
    BackgroundSelectDialogBase(GladeSearchpath* gladeSearchPath, Document* doc, Settings* settings, const char* title);
    ~BackgroundSelectDialogBase();

public:
    Settings* getSettings();
    void setSelected(size_t selected);

    void ok();  ///< As if the Select button was clicked

    inline GtkWindow* getWindow() const { return window.get(); }

protected:
    /// Adds the entry widgets, selects the first one and puts the keyboard focus on it
    void populate();

    /// Whether the entry is currently listed (derived classes may filter their entries)
    virtual bool isEntryVisible(size_t index) const;

    /// Call after the result of isEntryVisible() changed for some entries
    void refilter();

    /// Enable the Select button if an entry is selected and listed
    void updateOkButton();

    /// Texts of the page shown instead of the grid when there is nothing to pick
    void setEmptyState(const char* iconName, const char* title, const char* description);

    /// Select the first entry that is listed, if any
    void selectFirstVisible();

    /// Select an entry and move the keyboard focus to it
    void selectAndFocus(size_t index);

protected:
    xoj::util::GtkWindowUPtr window;

    Settings* settings = nullptr;
    GtkBox* optionsBox = nullptr;  ///< Above the grid, for the derived class' controls
    GtkFlowBox* flowBox = nullptr;
    GtkStack* contentStack = nullptr;
    AdwStatusPage* emptyPage = nullptr;
    GtkWidget* okButton = nullptr;

    Document* doc = nullptr;

    /// Selected entry, none if npos
    size_t selected = npos;

    /// Entries to display
    std::vector<std::unique_ptr<BaseElementView>> entries;

private:
    bool updatingSelection = false;
};

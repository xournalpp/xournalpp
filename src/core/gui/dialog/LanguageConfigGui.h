/*
 * Xournal++
 *
 * The configuration for a language in the Settings Dialog
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string, basic_string
#include <vector>  // for vector

#include <gtk/gtk.h>  // for GtkWidget, GtkBox

#include "util/raii/GObjectSPtr.h"

class Settings;
class GladeSearchpath;

class LanguageConfigGui {
public:
    /// @param comboRow The AdwComboRow listing the languages
    LanguageConfigGui(GtkWidget* comboRow, Settings* settings);

public:
    void saveSettings();

private:
    std::vector<std::string> availableLocales;

    GtkWidget* comboBox;

    Settings* settings;
};

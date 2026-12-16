/*
 * Xournal++
 *
 * Latex settings panel
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <gio/gio.h>  // for GCancellable, GSubprocess
#include <gtk/gtk.h>  // for GtkWidget

#include "gui/Builder.h"
#include "util/raii/AliveFlag.h"
#include "util/raii/GObjectSPtr.h"

#include "filesystem.h"

class GladeSearchpath;
class LatexSettings;

class LatexSettingsPanel {
public:
    explicit LatexSettingsPanel(GladeSearchpath*);
    ~LatexSettingsPanel();
    LatexSettingsPanel(const LatexSettingsPanel&) = delete;
    LatexSettingsPanel& operator=(const LatexSettingsPanel&) = delete;
    LatexSettingsPanel(const LatexSettingsPanel&&) = delete;
    LatexSettingsPanel& operator=(const LatexSettingsPanel&&) = delete;

    void load(const LatexSettings& settings);
    void save(LatexSettings& settings);
    void checkDeps();
    [[nodiscard]] bool isDepCheckRunning() const noexcept { return static_cast<bool>(depCheckCancellable); }

    /// The AdwPreferencesPage holding all LaTeX settings
    inline GtkWidget* getPanel() const { return panel; }

private:
    void cancelDepCheck();

    /**
     * @brief Update whether options accept input ("grayed-out" or not)
     *    based on the current panel state.
     */
    void updateWidgetSensitivity();

    void setTemplateFile(fs::path p);

    Builder builder;
    GtkWidget* panel;

    GtkWidget* cbAutoDepCheck;
    GtkWidget* sourceViewThemeSelector;
    GtkWidget* cbUseSystemFont;

    GtkWidget* templateFileRow;
    fs::path latexTemplateFile;
    xoj::util::GObjectSPtr<GCancellable> depCheckCancellable;
    xoj::util::GObjectSPtr<GSubprocess> depCheckProc;
    xoj::util::AliveFlag aliveFlag;
};

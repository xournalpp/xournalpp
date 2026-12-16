/*
 * Xournal++
 *
 * Latex dialog for an external editor
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */
#pragma once

#include <string>
#include <vector>

#include <glib.h>     // for gpointer
#include <gtk/gtk.h>  // for GtkWidget

#include "gui/GladeSearchpath.h"
#include "gui/dialog/AbstractLatexDialog.h"
#include "util/raii/AliveFlag.h"
#include "util/raii/GObjectSPtr.h"

class LatexController;

class ExtEdLatexDialog final: public AbstractLatexDialog {
public:
    ExtEdLatexDialog() = delete;
    ExtEdLatexDialog(const ExtEdLatexDialog& other) = delete;
    ExtEdLatexDialog& operator=(const ExtEdLatexDialog& other) = delete;
    ExtEdLatexDialog(GladeSearchpath* gladeSearchPath, std::unique_ptr<LatexController> texCtrl);
    ~ExtEdLatexDialog() override;

    std::string getBufferContents() override;

    /**
     * Parse editorCmd with g_shell_parse_argv and append filePath as a discrete argv element
     * so paths containing quotes or spaces are never corrupted by shell quoting.
     */
    static std::vector<std::string> buildEditorArgv(const std::string& editorCmd, const fs::path& filePath,
                                                    std::string& errorMsg);

private:
    void setCompilationStatus(bool isTexValid, bool isCompilationDone, const std::string& compilationOutput) override;

    /**
     * @brief a callback for the editor exiting
     */
    static void editorWaitCallback(GObject* processObj, GAsyncResult* res, gpointer data);

    /**
     * @brief Open the editor or do nothing if it's already open.
     */
    void openEditor();

    /**
     * @brief Reflect on the editor row whether the external editor is running.
     */
    void setEditorRunning(bool running);

private:
    GtkButton* btContEdit;
    AdwActionRow* editorRow;
    fs::path tempf;
    xoj::util::GObjectSPtr<GCancellable> editorCancellable;
    xoj::util::AliveFlag aliveFlag;
};

/*
 * Xournal++
 *
 * Dialog with export settings
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <adwaita.h>
#include <gtk/gtk.h>  // for GtkWindow

#include "gui/Builder.h"
#include "util/raii/GtkWindowUPtr.h"

class GladeSearchpath;
struct ExportParameters;

namespace xoj::popup {
class ExportDialog {
public:
    ExportDialog(GladeSearchpath* gladeSearchPath, size_t currentPage, size_t pageCount, bool hasPdfBackground,
                 std::function<void(std::unique_ptr<ExportParameters>)> callbackFun);
    ~ExportDialog();

public:
    inline GtkWindow* getWindow() const { return window.get(); }

private:
    /**
     * @brief Handler for changes in dropdown cbQuality
     */
    static void selectQualityCriterion(GObject* dropDown, GParamSpec*, ExportDialog* self);

    static void onSuccessCallback(ExportDialog* self);

    /**
     * @brief Check the custom range (if selected), show how many pages will be exported and enable/disable Export
     */
    void updateRange();

private:
    xoj::util::GtkWindowUPtr window;

    size_t currentPage = 0;
    size_t pageCount = 0;

    bool confirmed = false;
    bool hasPdfBackground = false;
    std::unique_ptr<ExportParameters> parameters;
    std::vector<std::string> pdfBackendIds;

    Builder builder;

    std::function<void(std::unique_ptr<ExportParameters>)> callbackFun;
};
};  // namespace xoj::popup

/*
 * Xournal++
 *
 * Dialog to select a Image (to insert as background)
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <gtk/gtk.h>  // for GtkButton, GtkWindow

#include "BackgroundSelectDialogBase.h"  // for BackgroundSelectDialogBase
#include "util/raii/AliveFlag.h"         // for AliveFlag

struct BackgroundImage;
class Document;
class GladeSearchpath;
class Settings;

class ImagesDialog final: public BackgroundSelectDialogBase {
public:
    ImagesDialog(GladeSearchpath* gladeSearchPath, Document* doc, Settings* settings,
                 std::function<void(BackgroundImage)> callback);
    ~ImagesDialog();

private:
    /**
     * Load all images form all pages
     */
    void loadImagesFromPages();

    /**
     * Check if this image is already displayed
     */
    bool isImageAlreadyInTheList(BackgroundImage& image);

    /// Let the user pick a new picture from disk and use it right away
    void chooseFile();

private:
    GtkWidget* fileChooserRow = nullptr;

    std::function<void(BackgroundImage)> callback;
    xoj::util::AliveFlag aliveFlag;
};

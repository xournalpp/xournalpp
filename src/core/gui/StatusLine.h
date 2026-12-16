#pragma once

#include <cstddef>

#include <gtk/gtk.h>

#include "control/zoom/ZoomListener.h"
#include "model/DocumentListener.h"
#include "util/Util.h"

class Control;
class MainWindow;

class StatusLine final: private DocumentListener, private ZoomListener {
public:
    StatusLine(Control& control, MainWindow& window);
    ~StatusLine() override;

    void updateTool();
    void setTextEditing(bool editing);
    void setSelectionActive(bool active);

private:
    void documentChanged(DocumentChangeType type) override;
    void pageInserted(size_t page) override;
    void pageDeleted(size_t page) override;
    void pageSelected(size_t page) override;
    void zoomChanged() override;

    void updatePage(size_t page);
    void updateHint();

    Control& control;
    GtkLabel* tool;
    GtkDrawingArea* color;
    GtkLabel* size;
    GtkLabel* hint;
    GtkButton* pageButton;
    GtkButton* zoomButton;
    bool textEditing = false;
    bool selectionActive = false;
    size_t lastPage = npos;
    size_t lastPageCount = npos;
    long lastZoomPercent = -1;
};

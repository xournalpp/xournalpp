/*
 * Xournal++
 *
 * Base class for Background selection dialog entry: a thumbnail with a caption, living in a GtkFlowBox
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string

#include <cairo.h>    // for cairo_t, cairo_surface_t
#include <gtk/gtk.h>  // for GtkWidget

#include "util/Util.h"  // for npos

class BackgroundSelectDialogBase;

class BaseElementView {
public:
    BaseElementView(size_t id, BackgroundSelectDialogBase* dlg);
    virtual ~BaseElementView();

public:
    /// The GtkFlowBoxChild of this entry (created on first use, once the derived class has its data)
    GtkWidget* getWidget();

    size_t getId() const;

    /// Update the caption
    void updateCaption();

protected:
    /**
     * Paint the contents. The cairo context is already scaled so that getContentWidth() x getContentHeight() fit
     * into the thumbnail
     */
    virtual void paintContents(cairo_t* cr) = 0;

    /**
     * Get the natural width of the content (any unit, only the aspect ratio matters)
     */
    virtual double getContentWidth() = 0;

    /**
     * Get the natural height of the content (same unit as getContentWidth())
     */
    virtual double getContentHeight() = 0;

    /// First caption line (e.g. "Page 3")
    virtual std::string getTitle() = 0;

    /// Second caption line, dimmed (e.g. "Already in use"). May be empty.
    virtual std::string getSubtitle() = 0;

    /// Call this when the content or the caption changed
    void repaint();

protected:
    BackgroundSelectDialogBase* dlg;

private:
    void paint(cairo_t* cr, int width, int height);
    void build();

    size_t id = npos;

    GtkWidget* widget = nullptr;  ///< GtkFlowBoxChild, owned by the flow box
    GtkWidget* drawingArea = nullptr;
    GtkWidget* titleLabel = nullptr;
    GtkWidget* subtitleLabel = nullptr;

    double zoom = 1;
    cairo_surface_t* crBuffer = nullptr;
};

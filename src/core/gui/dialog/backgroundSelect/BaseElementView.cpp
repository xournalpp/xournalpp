#include "BaseElementView.h"

#include <algorithm>  // for min
#include <cmath>      // for ceil

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect

#include "BackgroundSelectDialogBase.h"  // for BackgroundSelectDialogBase

/// A thumbnail never exceeds this box; the cell is always as large so that the grid stays regular
constexpr int THUMB_WIDTH = 132;
constexpr int THUMB_HEIGHT = 168;

BaseElementView::BaseElementView(size_t id, BackgroundSelectDialogBase* dlg): dlg(dlg), id(id) {}

BaseElementView::~BaseElementView() {
    if (this->drawingArea) {
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(this->drawingArea), nullptr, nullptr, nullptr);
    }
    if (this->crBuffer) {
        cairo_surface_destroy(this->crBuffer);
        this->crBuffer = nullptr;
    }
}

void BaseElementView::build() {
    this->widget = gtk_flow_box_child_new();

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(vbox, 6);
    gtk_widget_set_margin_bottom(vbox, 6);
    gtk_widget_set_margin_start(vbox, 6);
    gtk_widget_set_margin_end(vbox, 6);
    gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(widget), vbox);

    // Fixed size cell with the thumbnail centered in it
    GtkWidget* cell = gtk_center_box_new();
    gtk_widget_set_size_request(cell, THUMB_WIDTH + 8, THUMB_HEIGHT + 8);
    gtk_box_append(GTK_BOX(vbox), cell);

    double cw = std::max(1.0, getContentWidth());
    double ch = std::max(1.0, getContentHeight());
    this->zoom = std::min(static_cast<double>(THUMB_WIDTH) / cw, static_cast<double>(THUMB_HEIGHT) / ch);
    int w = std::max(1, static_cast<int>(std::lround(cw * zoom)));
    int h = std::max(1, static_cast<int>(std::lround(ch * zoom)));

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "card");
    gtk_widget_set_overflow(card, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, GTK_ALIGN_END);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(cell), card);

    this->drawingArea = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(drawingArea), w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(drawingArea), h);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(drawingArea),
                                   GtkDrawingAreaDrawFunc(+[](GtkDrawingArea*, cairo_t* cr, int width, int height,
                                                              gpointer element) {
                                       static_cast<BaseElementView*>(element)->paint(cr, width, height);
                                   }),
                                   this, nullptr);
    gtk_box_append(GTK_BOX(card), drawingArea);

    this->titleLabel = gtk_label_new(nullptr);
    gtk_label_set_ellipsize(GTK_LABEL(titleLabel), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(titleLabel), 16);
    gtk_widget_add_css_class(titleLabel, "caption-heading");
    gtk_box_append(GTK_BOX(vbox), titleLabel);

    this->subtitleLabel = gtk_label_new(nullptr);
    gtk_label_set_ellipsize(GTK_LABEL(subtitleLabel), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(subtitleLabel), 16);
    gtk_widget_add_css_class(subtitleLabel, "caption");
    gtk_widget_add_css_class(subtitleLabel, "dim-label");
    gtk_box_append(GTK_BOX(vbox), subtitleLabel);

    updateCaption();
}

void BaseElementView::updateCaption() {
    if (!widget) {
        return;
    }
    std::string title = getTitle();
    std::string subtitle = getSubtitle();
    gtk_label_set_text(GTK_LABEL(titleLabel), title.c_str());
    gtk_label_set_text(GTK_LABEL(subtitleLabel), subtitle.c_str());
    gtk_widget_set_visible(subtitleLabel, !subtitle.empty());

    std::string description = subtitle.empty() ? title : title + ", " + subtitle;
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, description.c_str(), -1);
}

void BaseElementView::repaint() {
    if (this->crBuffer) {
        cairo_surface_destroy(this->crBuffer);
        this->crBuffer = nullptr;
    }
    if (drawingArea) {
        gtk_widget_queue_draw(drawingArea);
    }
}

void BaseElementView::paint(cairo_t* cr, int width, int height) {
    if (this->crBuffer == nullptr) {
        // The content is rendered once (PDF pages are expensive) at the screen's resolution
        int scale = gtk_widget_get_scale_factor(this->drawingArea);
        this->crBuffer = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width * scale, height * scale);
        cairo_surface_set_device_scale(this->crBuffer, scale, scale);

        cairo_t* cr2 = cairo_create(this->crBuffer);
        cairo_scale(cr2, this->zoom, this->zoom);
        paintContents(cr2);
        cairo_destroy(cr2);
    }

    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_surface(cr, this->crBuffer, 0, 0);
    cairo_paint(cr);
}

auto BaseElementView::getWidget() -> GtkWidget* {
    if (!this->widget) {
        build();
    }
    return this->widget;
}

auto BaseElementView::getId() const -> size_t { return id; }

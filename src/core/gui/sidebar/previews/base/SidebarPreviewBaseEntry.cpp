#include "SidebarPreviewBaseEntry.h"

#include <algorithm>  // for max, min
#include <optional>   // for optional

#include <gdk/gdk.h>      // for GdkEvent, GDK_BUTTON_PRESS
#include <glib-object.h>  // for G_CALLBACK, g_object_ref
#include <gtk/gtk.h>      //

#include "control/Control.h"                // for Control
#include "control/jobs/XournalScheduler.h"  // for XournalScheduler
#include "control/settings/Settings.h"      // for Settings
#include "gui/Shadow.h"                     // for Shadow
#include "model/XojPage.h"                  // for XojPage
#include "util/Color.h"                     // for cairo_set_source_rgbi
#include "util/i18n.h"                      // for _
#include "util/safe_casts.h"                // for floor_cast

#include "SidebarPreviewBase.h"  // for SidebarPreviewBase

static constexpr int MAX_MINIATURE_SIZE = 500;  ///< in pixels - avoid things going very wrong when pages are huge

SidebarPreviewBaseEntry::SidebarPreviewBaseEntry(SidebarPreviewBase* sidebar, const PageRef& page):
        sidebar(sidebar), page(page), button(gtk_drawing_area_new(), xoj::util::adopt) {

    updateSize();
    gtk_widget_set_focusable(this->button.get(), true);
    gtk_widget_set_cursor_from_name(this->button.get(), "pointer");

    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(this->button.get()), drawCallback, this, nullptr);

    // Left click selects the preview entry
    GtkGesture* leftClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(leftClick), GDK_BUTTON_PRIMARY);
    g_signal_connect(leftClick, "released",
                     G_CALLBACK(+[](GtkGestureClick*, gint /*n_press*/, gdouble /*x*/, gdouble /*y*/, gpointer self) {
                         static_cast<SidebarPreviewBaseEntry*>(self)->mouseButtonPressCallback();
                     }),
                     this);
    gtk_widget_add_controller(this->button.get(), GTK_EVENT_CONTROLLER(leftClick));

    // Enter/Space on the focused thumbnail does what a primary click does
    GtkEventController* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state,
                                    gpointer self) -> gboolean {
                         if (state & gtk_accelerator_get_default_mod_mask()) {
                             return false;
                         }
                         switch (keyval) {
                             case GDK_KEY_Return:
                             case GDK_KEY_KP_Enter:
                             case GDK_KEY_ISO_Enter:
                             case GDK_KEY_space:
                             case GDK_KEY_KP_Space:
                                 static_cast<SidebarPreviewBaseEntry*>(self)->mouseButtonPressCallback();
                                 return true;
                             default:
                                 return false;
                         }
                     }),
                     this);
    gtk_widget_add_controller(this->button.get(), keys);

    // Right click selects and opens the context popover menu
    GtkGesture* rightClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rightClick), GDK_BUTTON_SECONDARY);
    g_signal_connect(rightClick, "pressed",
                     G_CALLBACK(+[](GtkGestureClick* gesture, gint /*n_press*/, gdouble x, gdouble y, gpointer self) {
                         auto* entry = static_cast<SidebarPreviewBaseEntry*>(self);
                         entry->mouseButtonPressCallback();
                         entry->sidebar->openPreviewContextMenu(
                                 gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)), x, y);
                     }),
                     this);
    gtk_widget_add_controller(this->button.get(), GTK_EVENT_CONTROLLER(rightClick));

    this->scaleNotifyId = g_signal_connect(
            this->button.get(), "notify::scale-factor",
            G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer self) {
                auto* entry = static_cast<SidebarPreviewBaseEntry*>(self);
                if (!gtk_widget_get_root(GTK_WIDGET(obj))) {
                    return;
                }
                const int newScale = std::max(1, gtk_widget_get_scale_factor(GTK_WIDGET(obj)));
                if (newScale != entry->DPIscaling) {
                    entry->DPIscaling = newScale;
                    {
                        std::lock_guard lock(entry->drawingMutex);
                        entry->buffer.reset();
                    }
                    entry->repaint();
                }
            }),
            this);
}

SidebarPreviewBaseEntry::~SidebarPreviewBaseEntry() {
    if (this->scaleNotifyId != 0 && this->button) {
        g_signal_handler_disconnect(this->button.get(), this->scaleNotifyId);
        this->scaleNotifyId = 0;
    }
    this->sidebar->getControl()->getScheduler()->removeSidebar(this);
}

void SidebarPreviewBaseEntry::drawCallback(GtkDrawingArea* /*area*/, cairo_t* cr, int /*width*/, int /*height*/,
                                           gpointer userData) {
    static_cast<SidebarPreviewBaseEntry*>(userData)->paint(cr);
}

void SidebarPreviewBaseEntry::setSelected(bool selected) {
    if (this->selected == selected) {
        return;
    }
    this->selected = selected;

    gtk_widget_queue_draw(this->button.get());
}

void SidebarPreviewBaseEntry::repaint() {
    if (!this->sidebar->isDisplayed()) {
        this->needsRepaint = true;
        return;
    }
    this->needsRepaint = false;
    sidebar->getControl()->getScheduler()->addRepaintSidebar(this);
}

void SidebarPreviewBaseEntry::repaintIfDirty() {
    if (this->needsRepaint) {
        this->repaint();
    }
}

void SidebarPreviewBaseEntry::drawLoadingPage() {
    const int w = std::max(1, this->imageWidth);
    const int h = std::max(1, this->imageHeight);
    const int scale = std::max(1, this->DPIscaling);
    this->buffer.reset(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w * scale, h * scale), xoj::util::adopt);
    cairo_surface_set_device_scale(this->buffer.get(), scale, scale);
    this->bufferDpiScale = scale;
    this->bufferRecolor.reset();

    double zoom = sidebar->getZoom();

    cairo_t* cr2 = cairo_create(this->buffer.get());
    cairo_matrix_t defaultMatrix = {0};
    cairo_get_matrix(cr2, &defaultMatrix);

    cairo_translate(cr2, Shadow::getShadowTopLeftSize() + 2, Shadow::getShadowTopLeftSize() + 2);

    cairo_scale(cr2, zoom, zoom);

    const char* txtLoading = _("Loading...");

    cairo_text_extents_t ex;
    cairo_set_source_rgb(cr2, 0.5, 0.5, 0.5);
    cairo_select_font_face(cr2, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr2, 70.0);
    cairo_text_extents(cr2, txtLoading, &ex);
    cairo_move_to(cr2, (page->getWidth() - ex.width) / 2 - ex.x_bearing,
                  (page->getHeight() - ex.height) / 2 - ex.y_bearing);
    cairo_text_path(cr2, txtLoading);
    cairo_fill(cr2);

    cairo_destroy(cr2);
}

void SidebarPreviewBaseEntry::paint(cairo_t* cr) {
    double height = page->getHeight() * sidebar->getZoom();
    double width = page->getWidth() * sidebar->getZoom();

    const int currentScale = std::max(1, gtk_widget_get_scale_factor(this->button.get()));
    if (currentScale != this->DPIscaling) {
        this->DPIscaling = currentScale;
    }

    if (this->selected) {
        Shadow::drawShadow(cr, Shadow::getShadowTopLeftSize(), Shadow::getShadowTopLeftSize(),
                           round_cast<int>(width) + 4, round_cast<int>(height) + 4);
        // Draw border
        Util::cairo_set_source_rgbi(cr, sidebar->getControl()->getSettings()->getBorderColor());
        cairo_set_line_width(cr, 2);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_BEVEL);

        cairo_rectangle(cr, Shadow::getShadowTopLeftSize() + 0.5, Shadow::getShadowTopLeftSize() + 0.5, width + 3,
                        height + 3);

        cairo_stroke(cr);
    } else {
        Shadow::drawShadow(cr, Shadow::getShadowTopLeftSize() + 2, Shadow::getShadowTopLeftSize() + 2,
                           round_cast<int>(width), round_cast<int>(height));
    }

    const auto& recolorParams = sidebar->getControl()->getSettings()->getRecolorParameters();
    const auto targetRecolor =
            recolorParams.recolorizeSidebarMiniatures ? std::make_optional(recolorParams.recolor) : std::nullopt;

    bool doRepaint = false;
    bool needsInlineRecolorFallback = false;
    {
        std::lock_guard lock(this->drawingMutex);
        if (!this->buffer) {
            drawLoadingPage();
            doRepaint = true;
        } else if (this->needsRepaint || this->bufferDpiScale != this->DPIscaling ||
                   this->bufferRecolor != targetRecolor) {
            doRepaint = true;
        }

        needsInlineRecolorFallback = targetRecolor.has_value() && !this->bufferRecolor.has_value();
        cairo_set_source_surface(cr, this->buffer.get(), 0, 0);
        cairo_paint(cr);
    }

    if (needsInlineRecolorFallback) {
        // Fallback while waiting for the background PreviewJob to deliver a pre-recolored buffer
        xoj::util::CairoSaveGuard const saveGuard(cr);
        cairo_rectangle(cr, Shadow::getShadowTopLeftSize() + 2, Shadow::getShadowTopLeftSize() + 2, width, height);
        cairo_clip(cr);
        targetRecolor->recolorCurrentCairoRegion(cr);
    }

    if (doRepaint) {
        this->repaint();
    }
}

void SidebarPreviewBaseEntry::updateSize() {
    this->DPIscaling = std::max(1, gtk_widget_get_scale_factor(this->button.get()));

    const int shadowPadding = Shadow::getShadowBottomRightSize() + Shadow::getShadowTopLeftSize() + 4;
    // To avoid having a black line, we use floor rather than ceil
    this->imageWidth =
            std::min(floor_cast<int>(page->getWidth() * sidebar->getZoom()) + shadowPadding, MAX_MINIATURE_SIZE);
    this->imageHeight =
            std::min(floor_cast<int>(page->getHeight() * sidebar->getZoom()) + shadowPadding, MAX_MINIATURE_SIZE);
    gtk_widget_set_size_request(this->button.get(), imageWidth, imageHeight);
}

auto SidebarPreviewBaseEntry::getWidget() const -> GtkWidget* { return this->button.get(); }

auto SidebarPreviewBaseEntry::getWidth() const -> int { return imageWidth; }

auto SidebarPreviewBaseEntry::getHeight() const -> int { return imageHeight; }

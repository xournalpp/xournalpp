#include "StatusLine.h"

#include <array>
#include <cmath>

#include "control/Control.h"
#include "control/ToolHandler.h"
#include "control/actions/ActionDatabase.h"
#include "control/zoom/ZoomControl.h"
#include "gui/MainWindow.h"
#include "gui/toolbarMenubar/ToolPageLayer.h"
#include "model/Document.h"
#include "util/i18n.h"

namespace {

const char* toolName(const ToolHandler& tools) {
    const auto drawing = tools.getDrawingType();
    if ((tools.getToolType() == TOOL_PEN || tools.getToolType() == TOOL_HIGHLIGHTER) && drawing >= DRAWING_TYPE_LINE) {
        return _(xoj::tool::getDrawingTypeSpec(drawing).displayName);
    }

    return _(xoj::tool::getToolSpec(tools.getToolType()).displayName);
}

}  // namespace

StatusLine::StatusLine(Control& control, MainWindow& window):
        control(control),
        tool(GTK_LABEL(window.get("statusTool"))),
        color(GTK_DRAWING_AREA(window.get("statusColor"))),
        size(GTK_LABEL(window.get("statusSize"))),
        hint(GTK_LABEL(window.get("statusHint"))),
        pageButton(GTK_BUTTON(window.get("statusPage"))),
        zoomButton(GTK_BUTTON(window.get("statusZoom"))) {
    gtk_box_append(GTK_BOX(window.get("statusLayer")),
                   ToolPageLayer::createCompactItem(control.getLayerController()).get());

    gtk_drawing_area_set_draw_func(
            color,
            +[](GtkDrawingArea* area, cairo_t* cr, int width, int height, gpointer data) {
                const auto ink = static_cast<Control*>(data)->getToolHandler()->getColorMaskAlpha();
                cairo_arc(cr, width / 2.0, height / 2.0, 4.0, 0.0, 2.0 * G_PI);
                cairo_set_source_rgb(cr, ink.red / 255.0, ink.green / 255.0, ink.blue / 255.0);
                cairo_fill_preserve(cr);

                GdkRGBA foreground;
                gtk_widget_get_color(GTK_WIDGET(area), &foreground);
                cairo_set_source_rgba(cr, foreground.red, foreground.green, foreground.blue, 0.25);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
            },
            &control, nullptr);
    g_signal_connect(zoomButton, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
                         static_cast<Control*>(data)->getActionDatabase()->fireChangeActionState(Action::ZOOM_FIT,
                                                                                                 true);
                     }),
                     &control);

    auto configureFixedLabel = [](GtkButton* btn, int widthChars, float xalign) {
        gtk_button_set_label(btn, "");
        if (GtkWidget* child = gtk_button_get_child(btn); GTK_IS_LABEL(child)) {
            gtk_label_set_width_chars(GTK_LABEL(child), widthChars);
            gtk_label_set_xalign(GTK_LABEL(child), xalign);
        }
    };
    configureFixedLabel(pageButton, 16, 0.5f);
    configureFixedLabel(zoomButton, 6, 1.0f);

    registerListener(&control);
    control.getZoomControl()->addZoomListener(this);
    updateTool();
    updatePage(control.getCurrentPageNo());
    zoomChanged();
}

StatusLine::~StatusLine() { control.getZoomControl()->removeZoomListener(this); }

void StatusLine::updateTool() {
    const auto& tools = *control.getToolHandler();
    gtk_label_set_text(tool, toolName(tools));
    gtk_widget_set_visible(GTK_WIDGET(color), tools.hasCapability(TOOL_CAP_COLOR));
    gtk_widget_queue_draw(GTK_WIDGET(color));

    constexpr std::array sizeNames{N_("Very Fine"), N_("Fine"), N_("Medium"), N_("Thick"), N_("Very Thick")};
    const auto toolSize = tools.getSize();
    const bool hasSize = tools.hasCapability(TOOL_CAP_SIZE) && toolSize < TOOL_SIZE_NONE;
    gtk_widget_set_visible(GTK_WIDGET(size), hasSize);
    if (hasSize) {
        gtk_label_set_text(size, _(sizeNames.at(toolSize)));
    }

    updateHint();
}

void StatusLine::setTextEditing(bool editing) {
    textEditing = editing;
    updateHint();
}

void StatusLine::setSelectionActive(bool active) {
    selectionActive = active;
    updateHint();
}

void StatusLine::updateHint() {
    const char* text;
    if (textEditing) {
        text = _("Esc finish · Ctrl+B bold");
    } else if (selectionActive) {
        text = _("Del delete · arrows nudge");
    } else if (control.getToolHandler()->getToolType() == TOOL_HAND) {
        text = _("Drag to pan");
    } else if (control.getToolHandler()->getToolType() == TOOL_TEXT) {
        text = _("Click to start typing");
    } else {
        text = _("Ctrl+K commands · ? shortcuts");
    }
    gtk_label_set_text(hint, text);
}

void StatusLine::documentChanged(DocumentChangeType) { updatePage(control.getCurrentPageNo()); }
void StatusLine::pageInserted(size_t) { updatePage(control.getCurrentPageNo()); }
void StatusLine::pageDeleted(size_t) { updatePage(control.getCurrentPageNo()); }
void StatusLine::pageSelected(size_t page) { updatePage(page); }

void StatusLine::updatePage(size_t page) {
    const auto count = control.getDocument()->getPageCount();
    const size_t displayPage = page < count ? page + 1 : 0;
    if (displayPage == this->lastPage && count == this->lastPageCount) {
        return;
    }
    this->lastPage = displayPage;
    this->lastPageCount = count;
    const auto text = FS(_F("Page {1} of {2}") % displayPage % count);
    gtk_button_set_label(pageButton, text.c_str());
}

void StatusLine::zoomChanged() {
    const long percent = std::lround(control.getZoomControl()->getZoomReal() * 100);
    if (percent == this->lastZoomPercent) {
        return;
    }
    this->lastZoomPercent = percent;
    gtk_button_set_label(zoomButton, FS(_F("{1}%") % percent).c_str());
}

#include "gui/dialog/AbstractLatexDialog.h"

#include <algorithm>  // for max, min
#include <memory>

#include "control/LatexController.h"
#include "model/TexImage.h"
#include "util/Range.h"
#include "util/i18n.h"  // for _

// Default background color of the preview.
const Color DEFAULT_PREVIEW_BACKGROUND = Colors::white;

AbstractLatexDialog::AbstractLatexDialog(std::unique_ptr<LatexController> ctrl):
        texCtrl{std::move(ctrl)}, previewBackgroundColor{DEFAULT_PREVIEW_BACKGROUND} {
    texCtrl->dlg = this;
}

AbstractLatexDialog::~AbstractLatexDialog() { texCtrl->dlg = nullptr; };

void AbstractLatexDialog::setCompilationStatus(bool isTexValid, bool isCompilationDone,
                                               const std::string& compilationOutput) {
    gtk_widget_set_sensitive(GTK_WIDGET(btOk), isTexValid && isCompilationDone);

    // Show the spinner while LaTeX is running
    gtk_spinner_set_spinning(texSpinner, !isCompilationDone);
    gtk_widget_set_visible(GTK_WIDGET(texSpinner), !isCompilationDone);

    if (isCompilationDone) {
        // Show the error notice only once LaTeX is done and the formula is invalid. Meanwhile, the previous state is
        // kept, so the notice does not flicker while typing. The now outdated preview is dimmed.
        gtk_revealer_set_reveal_child(texErrorRevealer, !isTexValid);
        gtk_widget_set_opacity(GTK_WIDGET(previewDrawingArea), isTexValid ? 1.0 : 0.3);
    }

    // Update the output pane and show its end, where LaTeX prints the error.
    gtk_text_buffer_set_text(compilationOutputTextBuffer, compilationOutput.c_str(), -1);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(compilationOutputTextBuffer, &end);
    gtk_text_buffer_place_cursor(compilationOutputTextBuffer, &end);
    gtk_text_view_scroll_to_mark(compilationOutputTextView, gtk_text_buffer_get_insert(compilationOutputTextBuffer), 0,
                                 false, 0, 0);
}

void AbstractLatexDialog::setTempRender(PopplerDocument* pdf) {
    if (poppler_document_get_n_pages(pdf) < 1) {
        return;
    }

    this->previewPdfPage.reset(poppler_document_get_page(pdf, 0), xoj::util::adopt);
    this->previewMask.reset();

    // Queue rendering the changed preview.
    gtk_widget_queue_draw(GTK_WIDGET(this->previewDrawingArea));
}

void AbstractLatexDialog::setPreviewBackgroundColor(Color newColor) { this->previewBackgroundColor = newColor; }

void AbstractLatexDialog::previewDrawFunc(GtkDrawingArea*, cairo_t* cr, int width, int height,
                                          AbstractLatexDialog* self) {

    // If we have nothing to render, do nothing!
    if (!self->previewPdfPage) {
        return;
    }

    Range pageRange(0, 0, 0, 0);
    poppler_page_get_size(self->previewPdfPage.get(), &pageRange.maxX, &pageRange.maxY);

    const double zoom =
            std::min(static_cast<double>(width) / pageRange.maxX, static_cast<double>(height) / pageRange.maxY);


    if (!self->previewMask.isInitialized() || self->previewMask.getZoom() < zoom) {
        // Need to rerender the preview
        self->previewMask = xoj::view::Mask(gtk_widget_get_scale_factor(GTK_WIDGET(self->previewDrawingArea)),
                                            pageRange, zoom, CAIRO_CONTENT_COLOR_ALPHA);
        poppler_page_render(self->previewPdfPage.get(), self->previewMask.get());
    }


    Util::cairo_set_source_rgbi(cr, self->previewBackgroundColor);
    cairo_paint(cr);

    // Center the rendering
    const double extraHorizontalSpace = std::max(0.0, width - pageRange.maxX * zoom);
    const double extraVerticalSpace = std::max(0.0, height - pageRange.maxY * zoom);
    cairo_translate(cr, 0.5 * extraHorizontalSpace, 0.5 * extraVerticalSpace);
    cairo_scale(cr, zoom, zoom);
    self->previewMask.paintTo(cr);
}

void AbstractLatexDialog::populateStandardWidgetsFromBuilder(Builder& builder) {
    previewDrawingArea = GTK_DRAWING_AREA(builder.get("texImage"));
    btOk = GTK_BUTTON(builder.get("btOk"));
    btCancel = GTK_BUTTON(builder.get("btCancel"));
    texErrorRevealer = GTK_REVEALER(builder.get("texErrorRevealer"));
    texSpinner = GTK_SPINNER(builder.get("texSpinner"));
    btToggleOutput = GTK_TOGGLE_BUTTON(builder.get("btToggleOutput"));
    windowTitle = ADW_WINDOW_TITLE(builder.get("windowTitle"));
    compilationOutputTextView = GTK_TEXT_VIEW(builder.get("texCommandOutputText"));
    compilationOutputTextBuffer = gtk_text_view_get_buffer(compilationOutputTextView);

    // The command output is folded away until asked for, either with the header bar toggle or from the error notice.
    g_object_bind_property(btToggleOutput, "active", builder.get("texOutputRevealer"), "reveal-child",
                           GBindingFlags(G_BINDING_SYNC_CREATE));
    g_signal_connect_swapped(builder.get("btErrorDetails"), "clicked", G_CALLBACK(+[](GtkToggleButton* toggle) {
                                 gtk_toggle_button_set_active(toggle, true);
                             }),
                             btToggleOutput);
}

void AbstractLatexDialog::connectStandardSignals() {
    // Ctrl+Enter confirms. The source editor would insert a newline for it, so catch it before the focused widget.
    {
        auto* shortcuts = gtk_shortcut_controller_new();
        gtk_event_controller_set_propagation_phase(shortcuts, GTK_PHASE_CAPTURE);
        auto* action = gtk_callback_action_new(
                +[](GtkWidget*, GVariant*, gpointer d) -> gboolean {
                    auto* self = static_cast<AbstractLatexDialog*>(d);
                    if (gtk_widget_get_sensitive(GTK_WIDGET(self->btOk))) {
                        gtk_widget_activate(GTK_WIDGET(self->btOk));
                    }
                    return true;
                },
                this, nullptr);
        gtk_shortcut_controller_add_shortcut(
                GTK_SHORTCUT_CONTROLLER(shortcuts),
                gtk_shortcut_new(gtk_alternative_trigger_new(gtk_keyval_trigger_new(GDK_KEY_Return, GDK_CONTROL_MASK),
                                                             gtk_keyval_trigger_new(GDK_KEY_KP_Enter, GDK_CONTROL_MASK)),
                                 action));
        gtk_widget_add_controller(GTK_WIDGET(window.get()), shortcuts);
    }

    // Editing a formula that is already on the page confirms with "Update", a new one with "Insert".
    if (dynamic_cast<const TexImage*>(texCtrl->selectedElem)) {
        adw_window_title_set_title(windowTitle, _("Edit LaTeX"));
        gtk_window_set_title(window.get(), _("Edit LaTeX"));
        gtk_button_set_label(btOk, _("Update"));
        gtk_widget_set_tooltip_text(GTK_WIDGET(btOk), _("Update the formula (Ctrl+Enter)"));
    }
    g_signal_connect(btCancel, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                         auto* self = static_cast<AbstractLatexDialog*>(d);
                         self->texCtrl->cancelEditing();
                         gtk_window_close(self->window.get());
                     }),
                     this);
    g_signal_connect(btOk, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                         auto* self = static_cast<AbstractLatexDialog*>(d);
                         self->texCtrl->insertTexImage();
                         gtk_window_close(self->window.get());
                     }),
                     this);

    gtk_drawing_area_set_draw_func(this->previewDrawingArea, GtkDrawingAreaDrawFunc(previewDrawFunc), this, nullptr);
    if (texCtrl->temporaryRender) {
        // Use preexisting pdf. No compilation is pending: the formula can be updated right away.
        setTempRender(texCtrl->temporaryRender->getPdf());
        AbstractLatexDialog::setCompilationStatus(texCtrl->isValidTex, true, texCtrl->texProcessOutput);
    }
}

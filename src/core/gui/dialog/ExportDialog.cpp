#include "ExportDialog.h"

#include <algorithm>  // for max, count
#include <stdexcept>  // for invalid_argument
#include <string>     // for string, to_string, operator+
#include <vector>     // for allocator

#include <glib-object.h>  // for G_CALLBACK, g_signal_connect

#include "control/jobs/ExportParameters.h"
#include "gui/Builder.h"
#include "util/ElementRange.h"  // for parse, PageRangeVector
#include "util/i18n.h"
#include "util/raii/GObjectSPtr.h"

class GladeSearchpath;

constexpr auto UI_FILE = "exportSettings.ui";
constexpr auto UI_DIALOG_NAME = "exportDialog";

using namespace xoj::popup;

static ExportFormat readFormat(AdwComboRow* dd) {
    // Matches the item order in exportSettings.ui (cbtExportFormat): PDF, PNG, SVG, XOJ
    switch (adw_combo_row_get_selected(dd)) {
        case 0:
            return EXPORT_GRAPHICS_PDF;
        case 1:
            return EXPORT_GRAPHICS_PNG;
        case 2:
            return EXPORT_GRAPHICS_SVG;
        case 3:
            return EXPORT_XOJ;
        default:
            g_warning("Unable to convert selected index %u to export format", adw_combo_row_get_selected(dd));
            return EXPORT_GRAPHICS_UNDEFINED;
    }
}

ExportDialog::ExportDialog(GladeSearchpath* gladeSearchPath, size_t currentPage, size_t pageCount,
                           bool hasPdfBackground, std::function<void(std::unique_ptr<ExportParameters>)> callbackFun):
        currentPage(currentPage), pageCount(pageCount), builder(gladeSearchPath, UI_FILE), callbackFun(callbackFun) {
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    const std::string allPagesSubtitle = FS(_F("Pages 1 to {1}") % pageCount);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(builder.get("rowRangeAll")), allPagesSubtitle.c_str());
    const std::string currentPageSubtitle = FS(_F("Page {1}") % currentPage);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(builder.get("rowRangeCurrent")), currentPageSubtitle.c_str());

    auto visibilityCb = +[](GObject* dd, GParamSpec*, ExportDialog* self) {
        auto fmt = readFormat(ADW_COMBO_ROW(dd));
        bool isPNG = fmt == EXPORT_GRAPHICS_PNG;
        bool isPDF = fmt == EXPORT_GRAPHICS_PDF;
        gtk_widget_set_visible(self->builder.get("cbQuality"), isPNG);
        gtk_widget_set_visible(self->builder.get("sbQualityValue"), isPNG);
        gtk_widget_set_visible(self->builder.get("cbProgressiveMode"), isPDF);
        // No need for backend selection if no pdf background is present.
        gtk_widget_set_visible(self->builder.get("cbtPdfExportBackend"), isPDF && self->hasPdfBackground);
    };
    this->hasPdfBackground = hasPdfBackground;
    visibilityCb(G_OBJECT(builder.get("cbtExportFormat")), nullptr, this);
    g_signal_connect(builder.get("cbtExportFormat"), "notify::selected", G_CALLBACK(visibilityCb), this);

    // Populate the PDF backend menu
    auto* cbt = ADW_COMBO_ROW(builder.get("cbtPdfExportBackend"));
    xoj::util::GObjectSPtr<GtkStringList> backendModel(gtk_string_list_new(nullptr), xoj::util::adopt);
    guint defaultIdx = 0;
    guint idx = 0;
    for (auto&& [id, name]: PdfExportBackend::getPrettyNamesOfAvailableBackends()) {
        pdfBackendIds.emplace_back(id);
        gtk_string_list_append(backendModel.get(), name);
        if (std::string_view(id) == PdfExportBackend::DEFAULT_ID_STRING) {
            defaultIdx = idx;
        }
        ++idx;
    }
    adw_combo_row_set_model(cbt, G_LIST_MODEL(backendModel.get()));
    adw_combo_row_set_selected(cbt, defaultIdx);

    // Radio rows: the range choice, the custom range text and the Export button are kept consistent by updateRange()
    auto rangeToggled = G_CALLBACK(+[](GtkCheckButton*, GParamSpec*, ExportDialog* self) { self->updateRange(); });
    g_signal_connect(builder.get("rdRangeAll"), "notify::active", rangeToggled, this);
    g_signal_connect(builder.get("rdRangeCurrent"), "notify::active", rangeToggled, this);
    g_signal_connect(builder.get("rdRangePages"), "notify::active", rangeToggled, this);
    // Typing a range selects it
    g_signal_connect(builder.get("txtPages"), "changed", G_CALLBACK(+[](GtkEditable* txt, ExportDialog* self) {
                         if (gtk_editable_get_text(txt)[0] != '\0') {
                             gtk_check_button_set_active(GTK_CHECK_BUTTON(self->builder.get("rdRangePages")), true);
                         }
                         self->updateRange();
                     }),
                     this);
    g_signal_connect(builder.get("cbQuality"), "notify::selected", G_CALLBACK(ExportDialog::selectQualityCriterion),
                     this);
    this->updateRange();

    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(ExportDialog::onSuccessCallback), this);

    // The format is the first thing to settle
    // (grabbed once mapped: a list box only tracks its cursor row from real focus changes)
    g_signal_connect_after(window.get(), "map",
                           G_CALLBACK(+[](GtkWidget*, gpointer format) { gtk_widget_grab_focus(GTK_WIDGET(format)); }),
                           builder.get("cbtExportFormat"));

    /**
     * The callback returns `false` so that the PopupWindowManager callback deleting `this` gets called as well.
     */
    g_signal_connect_swapped(window.get(), "close-request", G_CALLBACK(+[](ExportDialog* self) {
                                 if (self->confirmed && self->parameters) {
                                     self->callbackFun(std::move(self->parameters));
                                 }
                                 return false;
                             }),
                             this);
}

void ExportDialog::updateRange() {
    GtkWidget* btOk = builder.get("btOk");
    GtkWidget* txtPages = builder.get("txtPages");
    GtkWidget* groupPages = builder.get("groupPages");

    size_t count = 0;
    bool valid = true;
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(builder.get("rdRangePages")))) {
        try {
            std::vector<bool> seen(pageCount, false);
            for (auto&& r: ElementRange::parse(gtk_editable_get_text(GTK_EDITABLE(txtPages)), pageCount)) {
                for (size_t p = r.first; p <= r.last && p < pageCount; ++p) {
                    seen[p] = true;
                }
            }
            count = static_cast<size_t>(std::count(seen.begin(), seen.end(), true));
            valid = count > 0;
        } catch (const std::invalid_argument&) {
            valid = false;
        }
    } else if (gtk_check_button_get_active(GTK_CHECK_BUTTON(builder.get("rdRangeCurrent")))) {
        count = 1;
    } else {
        count = pageCount;
    }

    if (valid) {
        gtk_widget_remove_css_class(txtPages, "error");
        const std::string exportDesc = FS(_F("Pages to export: {1} of {2}") % count % pageCount);
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(groupPages), exportDesc.c_str());
    } else {
        gtk_widget_add_css_class(txtPages, "error");
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(groupPages),
                                              _("Enter page numbers or ranges, such as 1-3 or 1,3,5-7"));
    }
    gtk_widget_set_sensitive(btOk, valid);
}

ExportDialog::~ExportDialog() = default;

void ExportDialog::selectQualityCriterion(GObject* dropDown, GParamSpec*, ExportDialog* self) {
    guint activeCriterion = adw_combo_row_get_selected(ADW_COMBO_ROW(dropDown));
    auto* quality = ADW_SPIN_ROW(self->builder.get("sbQualityValue"));
    // The spin row is named after the criterion ("Resolution", "Width", "Height") and shows its unit
    if (auto* item = GTK_STRING_OBJECT(adw_combo_row_get_selected_item(ADW_COMBO_ROW(dropDown)))) {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(quality), gtk_string_object_get_string(item));
    }
    switch (activeCriterion) {
        case EXPORT_QUALITY_DPI:
            adw_action_row_set_subtitle(ADW_ACTION_ROW(quality), "dpi");
            adw_spin_row_set_adjustment(quality, GTK_ADJUSTMENT(self->builder.getObject("adjustmentDpi")));
            break;
        case EXPORT_QUALITY_WIDTH:
        case EXPORT_QUALITY_HEIGHT:
            adw_action_row_set_subtitle(ADW_ACTION_ROW(quality), "px");
            adw_spin_row_set_adjustment(quality, GTK_ADJUSTMENT(self->builder.getObject("adjustmentHeightWidth")));
            break;
        default:
            break;
    }
}

void ExportDialog::onSuccessCallback(ExportDialog* self) {
    // Commit a number typed in the quality field
    adw_spin_row_update(ADW_SPIN_ROW(self->builder.get("sbQualityValue")));

    self->confirmed = true;
    self->parameters = std::make_unique<ExportParameters>();
    self->parameters->progressiveMode =
            adw_switch_row_get_active(ADW_SWITCH_ROW(self->builder.get("cbProgressiveMode")));
    self->parameters->backgroundType = static_cast<ExportBackgroundType>(
            adw_combo_row_get_selected(ADW_COMBO_ROW(self->builder.get("cbBackgroundType"))));
    self->parameters->pageRanges = [self]() {
        GtkWidget* rdRangeCurrent = self->builder.get("rdRangeCurrent");
        GtkWidget* rdRangePages = self->builder.get("rdRangePages");

        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(rdRangePages))) {
            return ElementRange::parse(gtk_editable_get_text(GTK_EDITABLE(self->builder.get("txtPages"))),
                                       self->pageCount);
        }
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(rdRangeCurrent))) {
            PageRangeVector range;
            range.emplace_back(self->currentPage - 1, self->currentPage - 1);
            return range;
        }

        PageRangeVector range;
        range.emplace_back(0, self->pageCount - 1);
        return range;
    }();
    guint backendIdx = adw_combo_row_get_selected(ADW_COMBO_ROW(self->builder.get("cbtPdfExportBackend")));
    const char* backendId = (backendIdx < self->pdfBackendIds.size()) ? self->pdfBackendIds[backendIdx].c_str() :
                                                                        PdfExportBackend::DEFAULT_ID_STRING;
    self->parameters->pdfExportBackend = PdfExportBackend::fromString(backendId);
    self->parameters->qualityParameter = RasterImageQualityParameter(
            static_cast<ExportQualityCriterion>(
                    adw_combo_row_get_selected(ADW_COMBO_ROW(self->builder.get("cbQuality")))),
            static_cast<int>(adw_spin_row_get_value(ADW_SPIN_ROW(self->builder.get("sbQualityValue")))));
    self->parameters->format = readFormat(ADW_COMBO_ROW(self->builder.get("cbtExportFormat")));
    gtk_window_close(self->window.get());
}

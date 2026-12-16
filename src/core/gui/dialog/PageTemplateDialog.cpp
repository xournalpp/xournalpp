#include "PageTemplateDialog.h"

#include <cmath>     // for abs
#include <cstdio>    // for snprintf
#include <ctime>     // for localtime, strftime, time
#include <fstream>   // for ofstream, basic_ostream
#include <memory>    // for allocator, unique_ptr
#include <optional>  // for optional
#include <string>    // for string, operator<<

#include <gdk/gdk.h>      // for GdkRGBA
#include <glib-object.h>  // for G_CALLBACK, g_signal_c...

#include "control/pagetype/PageTypeHandler.h"     // for PageTypeInfo, PageType...
#include "control/settings/Settings.h"            // for Settings
#include "gui/Builder.h"                          // for Builder
#include "gui/dialog/FileChooserFiltersHelper.h"  // for addFilterXopt
#include "gui/PaperFormatUtils.h"                   // for PaperFormatUtils
#include "gui/dialog/XojOpenDlg.h"                // for XojOpenDlg
#include "gui/menus/popoverMenus/PageTypeSelectionPopoverGridOnly.h"
#include "gui/toolbarMenubar/ToolMenuHandler.h"
#include "model/FormatDefinitions.h"  // for FormatUnits, XOJ_UNITS
#include "model/PageType.h"           // for PageType
#include "util/Color.h"               // for GdkRGBA_to_argb, rgb_t...
#include "util/PathUtil.h"            // for fromGFile, readString
#include "util/PopupWindowWrapper.h"  // for PopupWindowWrapper
#include "util/XojMsgBox.h"           // for XojMsgBox
#include "util/i18n.h"                // for _
#include "util/raii/GObjectSPtr.h"    // for GObjectSPtr
#include "util/serdesstream.h"        // for serdes_stream

#include "FormatDialog.h"  // for FormatDialog
#include "XojSaveDlg.h"
#include "filesystem.h"  // for path

class GladeSearchpath;

constexpr auto UI_FILE = "pageTemplate.ui";
constexpr auto UI_DIALOG_NAME = "templateDialog";

using namespace xoj::popup;

PageTemplateDialog::PageTemplateDialog(GladeSearchpath* gladeSearchPath, Settings* settings, ToolMenuHandler* toolmenu,
                                       PageTypeHandler* types):
        gladeSearchPath(gladeSearchPath), settings(settings), toolMenuHandler(toolmenu), types(types) {
    model = settings->getPageTemplateSettings();

    Builder builder(gladeSearchPath, UI_FILE);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    // Needs to be initialized after this->window
    pageTypeSelectionMenu = std::make_unique<PageTypeSelectionPopoverGridOnly>(types, settings, this);
    backgroundTypeButton = GTK_MENU_BUTTON(builder.get("btBackgroundDropdown"));
    gtk_menu_button_set_popover(backgroundTypeButton, pageTypeSelectionMenu->getPopover());

    pageSizeRow = ADW_ACTION_ROW(builder.get("rowPageSize"));
    backgroundColorButton = GTK_COLOR_DIALOG_BUTTON(builder.get("cbBackgroundButton"));
    copyLastPageButton = ADW_SWITCH_ROW(builder.get("cbCopyLastPage"));
    copyLastPageSizeButton = ADW_SWITCH_ROW(builder.get("cbCopyLastPageSize"));

    // The explicit size / background rows do not apply while the current page is copied
    g_object_bind_property(copyLastPageSizeButton, "active", builder.get("rowPageSize"), "sensitive",
                           static_cast<GBindingFlags>(G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN));
    for (const char* id: {"rowBackgroundType", "rowBackgroundColor"}) {
        g_object_bind_property(copyLastPageButton, "active", builder.get(id), "sensitive",
                               static_cast<GBindingFlags>(G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN));
    }

    // Template files live in a secondary menu of the header bar
    {
        xoj::util::GObjectSPtr<GSimpleActionGroup> group(g_simple_action_group_new(), xoj::util::adopt);
        xoj::util::GObjectSPtr<GSimpleAction> save(g_simple_action_new("save", nullptr), xoj::util::adopt);
        xoj::util::GObjectSPtr<GSimpleAction> load(g_simple_action_new("load", nullptr), xoj::util::adopt);
        g_signal_connect_swapped(save.get(), "activate",
                                 G_CALLBACK(+[](PageTemplateDialog* self) { self->saveToFile(); }), this);
        g_signal_connect_swapped(load.get(), "activate",
                                 G_CALLBACK(+[](PageTemplateDialog* self) { self->loadFromFile(); }), this);
        g_action_map_add_action(G_ACTION_MAP(group.get()), G_ACTION(save.get()));
        g_action_map_add_action(G_ACTION_MAP(group.get()), G_ACTION(load.get()));
        gtk_widget_insert_action_group(GTK_WIDGET(window.get()), "template", G_ACTION_GROUP(group.get()));
    }

    g_signal_connect_swapped(builder.get("btChangePaperSize"), "clicked",
                             G_CALLBACK(+[](PageTemplateDialog* self) { self->showPageSizeDialog(); }), this);

    g_signal_connect_swapped(builder.get("btOk"), "clicked", G_CALLBACK(+[](PageTemplateDialog* self) {
                                 self->saveToModel();
                                 self->settings->setPageTemplateSettings(self->model);
                                 self->toolMenuHandler->setDefaultNewPageType(self->model.getPageInsertType());
                                 self->toolMenuHandler->setDefaultNewPaperSize(
                                         self->model.isCopyLastPageSize() ? std::nullopt :
                                                                            std::optional(PaperSize(self->model)));
                                 gtk_window_close(self->getWindow());
                             }),
                             this);

    updateDataFromModel();
}

PageTemplateDialog::~PageTemplateDialog() = default;

void PageTemplateDialog::updateDataFromModel() {
    GdkRGBA color = Util::rgb_to_GdkRGBA(model.getBackgroundColor());
    gtk_color_dialog_button_set_rgba(backgroundColorButton, &color);

    updatePageSize();

    pageTypeSelectionMenu->setSelectedPT(model.getBackgroundType());
    const auto* info = types->getInfoOn(model.getBackgroundType());
    changeCurrentPageBackground(info ? *info : PageTypeInfo{model.getBackgroundType(), _("Custom")});

    adw_switch_row_set_active(copyLastPageButton, model.isCopyLastPageSettings());
    adw_switch_row_set_active(copyLastPageSizeButton, model.isCopyLastPageSize());
}

void PageTemplateDialog::changeCurrentPageBackground(const PageTypeInfo& info) {
    model.setBackgroundType(info.page);

    gtk_menu_button_set_label(backgroundTypeButton, info.name.c_str());
}

void PageTemplateDialog::saveToModel() {
    model.setCopyLastPageSettings(adw_switch_row_get_active(copyLastPageButton));
    model.setCopyLastPageSize(adw_switch_row_get_active(copyLastPageSizeButton));

    if (const GdkRGBA* color = gtk_color_dialog_button_get_rgba(backgroundColorButton)) {
        model.setBackgroundColor(Util::GdkRGBA_to_argb(*color));
    }
}

void PageTemplateDialog::saveToFile() {
    saveToModel();

    time_t curtime = time(nullptr);
    char stime[128];
    strftime(stime, sizeof(stime), "%F-Template-%H-%M.xopt", localtime(&curtime));
    fs::path saveFilename = stime;  // There may be an issue here, if the C and C++ locales do not use the same encoding

    if (!settings->getLastSavePath().empty()) {
        saveFilename = settings->getLastSavePath() / saveFilename;
    }

    // The dialog may be closed (and deleted) while the file chooser is still open
    auto callback = [self = std::weak_ptr<PageTemplateDialog*>(selfRef)](std::optional<fs::path> file) {
        auto lock = self.lock();
        if (!lock || !file) {
            return;
        }
        PageTemplateDialog* parent = *lock;
        parent->settings->setLastSavePath(file->parent_path());

        auto out = serdes_stream<std::ofstream>(file.value());
        out << parent->model.toString();
    };
    auto popup = xoj::popup::PopupWindowWrapper<SaveExportDialog>(settings, std::move(saveFilename), _("Save File"),
                                                                  _("Save"), xoj::FileTypes::XOPT, std::move(callback));
    popup.showNative(GTK_WINDOW(this->getWindow()));
}

void PageTemplateDialog::loadFromFile() {
    xoj::OpenDlg::showOpenTemplateDialog(this->getWindow(), settings,
                                         [self = std::weak_ptr<PageTemplateDialog*>(selfRef)](fs::path path) {
                                             // The dialog may be closed (and deleted) while the file chooser is still
                                             // open
                                             auto lock = self.lock();
                                             if (!lock) {
                                                 return;
                                             }
                                             PageTemplateDialog* dlg = *lock;
                                             auto contents = Util::readString(path);
                                             if (!contents.has_value()) {
                                                 return;
                                             }
                                             dlg->model.parse(*contents);

                                             dlg->updateDataFromModel();
                                         });
}

void PageTemplateDialog::updatePageSize() {
    const FormatUnits* formatUnit = &XOJ_UNITS[settings->getSizeUnitIndex()];

    // "A4 · 210 × 297 mm" (the name only when the size is a known paper size)
    std::string pageSize = PaperFormatUtils::formatDimension(model.getPageWidth() / formatUnit->scale) + " \u00d7 " +
                           PaperFormatUtils::formatDimension(model.getPageHeight() / formatUnit->scale) + " " +
                           formatUnit->name;

    PaperFormatUtils::PaperFormatMenuOptionVector known;
    PaperFormatUtils::loadDefaultPaperSizes(known);
    for (auto& entry: known) {
        auto* paper = std::get<xoj::util::GtkPaperSizeUPtr>(entry).get();
        double w = gtk_paper_size_get_width(paper, GTK_UNIT_POINTS);
        double h = gtk_paper_size_get_height(paper, GTK_UNIT_POINTS);
        auto approx = [](double a, double b) { return std::abs(a - b) < 1.0; };
        if ((approx(w, model.getPageWidth()) && approx(h, model.getPageHeight())) ||
            (approx(h, model.getPageWidth()) && approx(w, model.getPageHeight()))) {
            std::string name = gtk_paper_size_get_display_name(paper);
            if (name.rfind("custom_", 0) == 0) {
                name = name.substr(7);
            }
            pageSize = name + " \u00b7 " + pageSize;
            break;
        }
    }

    adw_action_row_set_subtitle(pageSizeRow, pageSize.c_str());
}

void PageTemplateDialog::showPageSizeDialog() {
    auto popup = xoj::popup::PopupWindowWrapper<xoj::popup::FormatDialog>(gladeSearchPath, settings,
                                                                          model.getPageWidth(), model.getPageHeight(),
                                                                          [self = std::weak_ptr<PageTemplateDialog*>(selfRef)](double width, double height) {
                                                                              auto lock = self.lock();
                                                                              if (!lock) {
                                                                                  return;
                                                                              }
                                                                              PageTemplateDialog* dlg = *lock;
                                                                              dlg->model.setPageWidth(width);
                                                                              dlg->model.setPageHeight(height);

                                                                              dlg->updatePageSize();
                                                                          });
    popup.show(this->getWindow());
}

/**
 * The dialog was confirmed / saved
 */
auto PageTemplateDialog::isSaved() const -> bool { return saved; }

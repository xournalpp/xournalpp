#include "StartPage.h"

#include "control/MainControl.h"
#include "control/RecentManager.h"
#include "util/PathUtil.h"
#include "util/XojMsgBox.h"
#include "util/glib_casts.h"
#include "util/gtk4_helper.h"
#include "util/i18n.h"

#include "Builder.h"
#include "filesystem.h"

constexpr auto UI_FILE = "startPage.glade";


static void addButton(GtkWidget* box, const RecentManager::GtkRecentInfoSPtr& file, MainControl& ctrl) {
    struct ButtonCallbackData {
        MainControl& ctrl;
        RecentManager::GtkRecentInfoSPtr file;
    };
    auto buttonCallback = +[](GtkButton*, gpointer d) {
        auto* data = static_cast<ButtonCallbackData*>(d);
        if (auto opt = Util::fromUri(gtk_recent_info_get_uri(data->file.get()))) {
            try {
                if (fs::exists(opt.value())) {
                    data->ctrl.openFile(opt.value());
                } else {
                    const std::string msg = FS(_F("File {1} does not exist.") % opt->u8string());
                    XojMsgBox::showErrorToUser(data->ctrl.getGtkWindow(), msg);
                }
            } catch (const fs::filesystem_error& e) {
                const std::string msg = FS(_F("Filesystem error: {1}\n"
                                              "Sorry, Xournal++ cannot open the file: {2}\n"
                                              "Consider copying the file to a local directory.") %
                                           e.what() % opt->u8string());
                XojMsgBox::showErrorToUser(data->ctrl.getGtkWindow(), msg);
            }
        } else {
            std::string msg = FS(_F("Unable to open URI {1}") % gtk_recent_info_get_uri(data->file.get()));
            XojMsgBox::showErrorToUser(data->ctrl.getGtkWindow(), msg);
        }
    };
    auto* btn = gtk_button_new_with_label(gtk_recent_info_get_display_name(file.get()));
    gtk_widget_add_css_class(btn, "start-page-file-button");
    g_signal_connect_data(btn, "clicked", G_CALLBACK(buttonCallback), new ButtonCallbackData(ctrl, std::move(file)),
                          xoj::util::closure_notify_cb<ButtonCallbackData>, GConnectFlags(0));
    gtk_box_append(GTK_BOX(box), btn);
}

StartPage::StartPage(GladeSearchpath* gladeSearchPath, MainControl& control): control(control) {
    this->widget.reset(Builder(gladeSearchPath, UI_FILE).get("startpage"), xoj::util::ref);

    auto recentFiles = RecentManager::getRecentFiles();
    if (recentFiles.recentPdfFiles.empty() && recentFiles.recentXoppFiles.empty()) {
        gtk_box_append(GTK_BOX(getWidget()), gtk_label_new("Xournal++"));
    } else {
        auto* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        for (const auto& file: recentFiles.recentXoppFiles) {
            addButton(box, file, control);
        }
        if (!recentFiles.recentPdfFiles.empty() && !recentFiles.recentXoppFiles.empty()) {
            gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        }
        for (const auto& file: recentFiles.recentPdfFiles) {
            addButton(box, file, control);
        }
        gtk_box_append(GTK_BOX(getWidget()), box);
    }

#if GTK_MAJOR_VERSION == 3
    gtk_widget_show_all(getWidget());
#endif
}

StartPage::~StartPage() = default;

GtkWidget* StartPage::getWidget() const { return widget.get(); }

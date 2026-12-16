#include "AboutDialog.h"

#include <sstream>
#include <string>

#include <adwaita.h>
#include <gtk/gtk.h>

#include "util/PlaceholderString.h"  // for PlaceholderString
#include "util/i18n.h"               // for _

#include "config-git.h"  // for GIT_COMMIT_ID
#include "config.h"      // for PROJECT_VERSION

class GladeSearchpath;

constexpr auto APP_ID = "com.github.xournalpp.xournalpp";
constexpr auto GIT_REPO = "https://github.com/xournalpp/xournalpp";
constexpr auto ISSUE_URL = "https://github.com/xournalpp/xournalpp/issues";
constexpr auto SUPPORT_URL = "https://github.com/xournalpp/xournalpp/discussions";
constexpr auto WEBSITE = "https://xournalpp.github.io";
constexpr auto AUTHORS_LINK = "https://raw.githubusercontent.com/xournalpp/xournalpp/master/AUTHORS";

static GtkWindow* constructWindow() {
    AdwAboutWindow* about = ADW_ABOUT_WINDOW(adw_about_window_new());

    adw_about_window_set_application_name(about, "Xournal++");
    adw_about_window_set_application_icon(about, APP_ID);
    adw_about_window_set_version(about, PROJECT_VERSION);
    adw_about_window_set_developer_name(about, _("The Xournal++ Team"));
    adw_about_window_set_comments(about, _("Handwriting notetaking software with PDF annotation support"));
    adw_about_window_set_website(about, WEBSITE);
    adw_about_window_set_issue_url(about, ISSUE_URL);
    adw_about_window_set_support_url(about, SUPPORT_URL);
    adw_about_window_set_copyright(about, "© 2011–2026 The Xournal++ Team");
    adw_about_window_set_license_type(about, GTK_LICENSE_GPL_2_0);

    const char* developers[] = {"The Xournal++ Team", nullptr};
    adw_about_window_set_developers(about, developers);

    adw_about_window_add_link(about, _("GitHub Repository"), GIT_REPO);
    adw_about_window_add_link(about, _("See the full list of contributors"), AUTHORS_LINK);

    std::ostringstream debugInfo;
    debugInfo << "Xournal++ " << PROJECT_VERSION << "\n";
    debugInfo << "Built on: " << __DATE__ << ", " << __TIME__ << "\n";
    debugInfo << "GTK Version: " << gtk_get_major_version() << "." << gtk_get_minor_version() << "."
              << gtk_get_micro_version() << "\n";
    debugInfo << "Libadwaita Version: " << adw_get_major_version() << "." << adw_get_minor_version() << "."
              << adw_get_micro_version() << "\n";
    const std::string gitCommitId{GIT_COMMIT_ID};
    if (!gitCommitId.empty()) {
        debugInfo << "Git commit: " << gitCommitId << "\n";
    }
    adw_about_window_set_debug_info(about, debugInfo.str().c_str());
    adw_about_window_set_debug_info_filename(about, "xournalpp-debug-info.txt");

    return GTK_WINDOW(about);
}

xoj::popup::AboutDialog::AboutDialog(GladeSearchpath*): window(constructWindow()) {}

xoj::popup::AboutDialog::~AboutDialog() = default;

#include "LanguageConfigGui.h"

#include <algorithm>  // for find, lower_bound, sort
#include <cstdlib>    // for setenv
#include <memory>     // for allocator, __alloc_traits<>::...

#include <adwaita.h>
#include <glib.h>  // for g_warning, guint

#include "control/settings/Settings.h"  // for Settings
#include "util/PathUtil.h"              // for getGettextFilepath, getLocale...
#include "util/StringUtils.h"           // for StringUtils
#include "util/XojMsgBox.h"             // for XojMsgBox
#include "util/i18n.h"                  // for _
#include "util/raii/GObjectSPtr.h"

#include "config.h"      // for GETTEXT_PACKAGE
#include "filesystem.h"  // for directory_iterator, operator/

LanguageConfigGui::LanguageConfigGui(GtkWidget* comboRow, Settings* settings): comboBox(comboRow), settings(settings) {
    // Fetch available locales
    try {
        fs::path baseLocaleDir = Util::getGettextFilepath(Util::getLocalePath());
        for (auto const& d: fs::directory_iterator(baseLocaleDir)) {
            if (auto mofile = (d.path() / "LC_MESSAGES" / GETTEXT_PACKAGE) += ".mo"; fs::exists(mofile)) {
                auto u8path = d.path().filename().u8string();
                auto casted = char_cast(u8path);
                availableLocales.emplace_back(casted.begin(), casted.end());
            }
        }
    } catch (const fs::filesystem_error& e) {
        g_warning("Failed to fetch available locales:\n%s", e.what());
    }
    std::sort(availableLocales.begin(), availableLocales.end());

    // No pot file for English
    if (auto enPos = std::lower_bound(availableLocales.begin(), availableLocales.end(), "en");
        enPos != availableLocales.end() && !StringUtils::startsWith(*enPos, "en")) {
        availableLocales.insert(enPos, "en");
    }

    // Default
    availableLocales.insert(availableLocales.begin(), _("System Default"));

    xoj::util::GObjectSPtr<GtkStringList> gtkAvailableLocales(gtk_string_list_new(nullptr), xoj::util::adopt);
    for (auto const& i: availableLocales) {
        gtk_string_list_append(gtkAvailableLocales.get(), i.c_str());
    }
    adw_combo_row_set_model(ADW_COMBO_ROW(comboBox), G_LIST_MODEL(gtkAvailableLocales.get()));

    // Set the current locale if previously selected
    auto prefPos = [&]() {
        if (auto preferred = settings->getPreferredLocale(); !preferred.empty()) {
            if (auto &&endi = availableLocales.end(), prefPos = std::find(availableLocales.begin(), endi, preferred);
                prefPos != endi) {
                return prefPos;
            }
            XojMsgBox::showErrorToUser(nullptr, _("Previously selected language not available anymore!"));
        }
        // Use system default
        return availableLocales.begin();
    }();
    adw_combo_row_set_selected(ADW_COMBO_ROW(comboBox),
                               static_cast<guint>(std::distance(availableLocales.begin(), prefPos)));
}


void LanguageConfigGui::saveSettings() {
    guint pos = adw_combo_row_get_selected(ADW_COMBO_ROW(comboBox));
    auto pref = (pos == 0 || pos == GTK_INVALID_LIST_POSITION || pos >= availableLocales.size()) ? "" :
                                                                                                   availableLocales[pos];

    settings->setPreferredLocale(pref);
    settings->customSettingsChanged();
#ifdef _WIN32
    _putenv_s("LANGUAGE", this->settings->getPreferredLocale().c_str());
#else
    setenv("LANGUAGE", this->settings->getPreferredLocale().c_str(), 1);
#endif
}

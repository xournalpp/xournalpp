#include "IconNameHelper.h"

#include <gtk/gtk.h>  // for gtk_icon_theme_get_for_display

#include "control/settings/Settings.h"  // for Settings

IconNameHelper::IconNameHelper(Settings* settings): settings(settings) {}

auto IconNameHelper::iconName(const char* icon) const -> std::string {
    std::string xoppName = std::string("xopp-") + icon;
    auto* display = gdk_display_get_default();
    auto* iconTheme = display ? gtk_icon_theme_get_for_display(display) : nullptr;
    auto iconName = this->settings->areStockIconsUsed() && iconTheme && gtk_icon_theme_has_icon(iconTheme, icon) ?
                            std::string(icon) :
                            xoppName;
    return iconName;
}

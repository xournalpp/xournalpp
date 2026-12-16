#include "GladeGui.h"

#include <cstdlib>  // for exit
#include <string_view>

#include <glib-object.h>  // for g_object_add_weak_pointer
#include <glib.h>         // for g_error_free, GError, g_warning

#include "util/PlaceholderString.h"  // for PlaceholderString
#include "util/StringUtils.h"        // for char_cast
#include "util/XojMsgBox.h"          // for XojMsgBox
#include "util/i18n.h"               // for FS, _F

#include "GladeSearchpath.h"  // for GladeSearchpath
#include "filesystem.h"       // for path

namespace {
fs::path resolveUiFile(GladeSearchpath* gladeSearchPath, const std::string& filename) {
    constexpr std::string_view gladeExt = ".glade";
    if (filename.size() >= gladeExt.size() &&
        filename.compare(filename.size() - gladeExt.size(), gladeExt.size(), gladeExt) == 0) {
        std::string uiName = filename.substr(0, filename.size() - gladeExt.size()) + ".ui";
        if (auto uiPath = gladeSearchPath->findFile("", uiName); !uiPath.empty()) {
            return uiPath;
        }
    }
    return gladeSearchPath->findFile("", filename);
}
}  // namespace

GladeGui::GladeGui(GladeSearchpath* gladeSearchPath, const std::string& glade, const std::string& mainWnd) {
    this->gladeSearchPath = gladeSearchPath;

    auto filepath = resolveUiFile(this->gladeSearchPath, glade);

    GError* error = nullptr;
    builder.reset(gtk_builder_new(), xoj::util::adopt);

    if (!gtk_builder_add_from_file(builder.get(), char_cast(filepath.u8string().c_str()), &error)) {
        std::string msg = FS(_F("Error loading UI file \"{1}\" (try to load \"{2}\")") % glade %
                             char_cast(filepath.u8string()));

        if (error != nullptr) {
            msg += "\n";
            msg += error->message;
            g_error_free(error);
        }
        XojMsgBox::showErrorAndQuit(msg, -1);
    }

    this->window = get(mainWnd);
    if (this->window) {
        g_object_add_weak_pointer(G_OBJECT(this->window), reinterpret_cast<gpointer*>(&this->window));
    }
}

GladeGui::~GladeGui() {
    if (this->window) {
        GtkWidget* w = this->window;
        g_object_remove_weak_pointer(G_OBJECT(w), reinterpret_cast<gpointer*>(&this->window));
        this->window = nullptr;
        if (GTK_IS_WINDOW(w)) {
            gtk_window_destroy(GTK_WINDOW(w));
        }
    }
}

auto GladeGui::get(const std::string& name) -> GtkWidget* {
    GtkWidget* w = GTK_WIDGET(gtk_builder_get_object(builder.get(), name.c_str()));
    if (w == nullptr) {
        g_warning("GladeGui::get: Could not find UI Widget: \"%s\"", name.c_str());
    }
    return w;
}

auto GladeGui::getWindow() const -> GtkWidget* { return this->window; }

auto GladeGui::getGladeSearchPath() const -> GladeSearchpath* { return this->gladeSearchPath; }

auto GladeGui::getBuilder() const -> GtkBuilder* { return this->builder.get(); }

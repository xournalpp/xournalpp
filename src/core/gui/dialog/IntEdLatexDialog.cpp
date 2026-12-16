/*
 * Xournal++
 *
 * Latex implementation
 *
 * @author W Brenna
 * http://wbrenna.ca
 *
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#include "IntEdLatexDialog.h"

#include <mutex>    // for call_once, once_flag
#include <sstream>  // for operator<<, basic_ostream
#include <utility>  // for move

#include <glib.h>              // for g_free, gpointer, guint
#include <poppler-document.h>  // for poppler_document_get_n_p...
#include <poppler-page.h>      // for poppler_page_get_size

#include "AbstractLatexDialog.h"
#include "config-features.h"

#ifdef ENABLE_GTK_SOURCEVIEW
#include <adwaita.h>                  // for adw_style_manager_get_dark
#include <gtksourceview/gtksource.h>  // for GTK_SOURCE_VIEW, gtk_sou...
#endif

#include "control/LatexController.h"
#include "control/settings/LatexSettings.h"  // for LatexSettings
#include "gui/Builder.h"
#include "model/Font.h"        // for XojFont
#include "util/StringUtils.h"  // for replace_pair, StringUtils
#include "util/i18n.h"        // for _
#include "util/raii/CStringWrapper.h"

class GladeSearchpath;

#ifdef ENABLE_GTK_SOURCEVIEW
namespace {
/// The chosen editor scheme in the variant that matches the app's light/dark style: "classic" becomes
/// "classic-dark" in dark mode and "Adwaita-dark" becomes "Adwaita" in light mode, when that variant exists.
auto schemeForStyle(GtkSourceStyleSchemeManager* manager, std::string id, bool dark) -> GtkSourceStyleScheme* {
    if (id.empty()) {
        id = "Adwaita";
    }
    const std::string suffix = "-dark";
    const bool isDark = id.size() > suffix.size() && id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0;
    std::string variant = id;
    if (dark && !isDark) {
        variant = id + suffix;
    } else if (!dark && isDark) {
        variant = id.substr(0, id.size() - suffix.size());
    }
    if (auto* scheme = gtk_source_style_scheme_manager_get_scheme(manager, variant.c_str())) {
        return scheme;
    }
    return gtk_source_style_scheme_manager_get_scheme(manager, id.c_str());
}

void applySchemeForStyle(GtkSourceBuffer* buffer) {
    const char* id = static_cast<const char*>(g_object_get_data(G_OBJECT(buffer), "xopp-scheme-id"));
    const bool dark = adw_style_manager_get_dark(adw_style_manager_get_default());
    if (auto* scheme = schemeForStyle(gtk_source_style_scheme_manager_get_default(), id ? id : "", dark)) {
        gtk_source_buffer_set_style_scheme(buffer, scheme);
    }
}
}  // namespace
#endif

constexpr auto UI_FILE_NAME = "intEdTexDialog.ui";
constexpr auto UI_DIALOG_ID = "intEdTexDialog";

constexpr auto TEX_BOX_WIDGET_NAME = "texBox";

IntEdLatexDialog::IntEdLatexDialog(GladeSearchpath* gladeSearchPath, std::unique_ptr<LatexController> ctrl):
        AbstractLatexDialog(std::move(ctrl)), cssProvider(gtk_css_provider_new(), xoj::util::adopt) {

    Builder builder(gladeSearchPath, UI_FILE_NAME);
    window.reset(GTK_WINDOW(builder.get(UI_DIALOG_ID)));

    populateStandardWidgetsFromBuilder(builder);

#ifdef ENABLE_GTK_SOURCEVIEW
    static std::once_flag sourceInitFlag;
    std::call_once(sourceInitFlag, []() { gtk_source_init(); });
    this->texBox = gtk_source_view_new();
#else
    this->texBox = gtk_text_view_new();
#endif

    gtk_widget_set_name(this->texBox, TEX_BOX_WIDGET_NAME);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(this->texBox), true);

    this->textBuffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(this->texBox));
    const auto& settings = texCtrl->settings;
    if (texCtrl->initialTex.empty()) {
        gtk_text_buffer_set_text(this->textBuffer, settings.defaultText.c_str(), -1);
        // Preselect the default
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(this->textBuffer, &start, &end);
        gtk_text_buffer_select_range(this->textBuffer, &start, &end);
    } else {
        gtk_text_buffer_set_text(this->textBuffer, texCtrl->initialTex.c_str(), -1);
    }

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(builder.get("texBoxContainer")), this->texBox);
    gtk_accessible_update_property(GTK_ACCESSIBLE(this->texBox), GTK_ACCESSIBLE_PROPERTY_LABEL, _("TeX source"), -1);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(this->texBox), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(this->texBox), 8);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(this->texBox), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(this->texBox), 12);

    // The formula is what the user came to type: start in the editor
    gtk_window_set_focus(window.get(), this->texBox);


#ifdef ENABLE_GTK_SOURCEVIEW
    // We own neither the languageManager nor the sourceLanguage.
    // Do not attempt to free them.
    GtkSourceLanguageManager* lm = gtk_source_language_manager_get_default();

    // Select the TeX highlighting scheme
    GtkSourceLanguage* lang = gtk_source_language_manager_guess_language(lm, "file.tex", nullptr);

    if (settings.sourceViewSyntaxHighlight) {
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(this->textBuffer), lang);
    }

    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(this->texBox), settings.sourceViewAutoIndent);
    gtk_source_view_set_indent_on_tab(GTK_SOURCE_VIEW(this->texBox), settings.sourceViewAutoIndent);

    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(this->texBox), settings.sourceViewShowLineNumbers);

    // Follow the app's light/dark style, also when it changes while the dialog is open
    g_object_set_data_full(G_OBJECT(this->textBuffer), "xopp-scheme-id", g_strdup(settings.sourceViewThemeId.c_str()),
                           g_free);
    applySchemeForStyle(GTK_SOURCE_BUFFER(this->textBuffer));
    g_signal_connect_object(adw_style_manager_get_default(), "notify::dark",
                            G_CALLBACK(+[](GObject*, GParamSpec*, gpointer buffer) {
                                applySchemeForStyle(GTK_SOURCE_BUFFER(buffer));
                            }),
                            this->textBuffer, G_CONNECT_DEFAULT);
#endif

    // Enable/disable word-wrap.
    GtkWrapMode texBoxWrapMode = GTK_WRAP_NONE;
    if (settings.editorWordWrap) {
        texBoxWrapMode = GTK_WRAP_WORD_CHAR;
    }

    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(this->texBox), texBoxWrapMode);

    std::stringstream texBoxCssBuilder;
    if (settings.useCustomEditorFont) {
        std::string fontName = settings.editorFont.getName();

        // Escape "'" and "\" characters in the fontName
        StringUtils::replaceAllChars(fontName, {replace_pair('\\', "\\\\")});
        StringUtils::replaceAllChars(fontName, {replace_pair('\'', "\\'")});

        texBoxCssBuilder << "#" << TEX_BOX_WIDGET_NAME << " {";
        texBoxCssBuilder << "  font-size: " << settings.editorFont.getSize() << "pt;";
        texBoxCssBuilder << "  font-family: '" << fontName << "';";
        texBoxCssBuilder << " } ";

#if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(this->cssProvider.get(), texBoxCssBuilder.str().c_str());
#else
        gtk_css_provider_load_from_data(this->cssProvider.get(), texBoxCssBuilder.str().c_str(), -1);
#endif

        if (GdkDisplay* display = gdk_display_get_default()) {
            gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(this->cssProvider.get()),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            this->cssProviderInstalled = true;
        }
    }

    connectStandardSignals();

    /*
     * Connect handleTexChanged() to the text buffer containing the latex code, to trigger rebuilds upon code changes.
     */
    g_signal_connect(this->getTextBuffer(), "changed", G_CALLBACK(+[](GtkTextBuffer*, gpointer ctrl) {
                         LatexController::handleTexChanged(static_cast<LatexController*>(ctrl));
                     }),
                     texCtrl.get());

    g_signal_connect(this->getWindow(), "close-request", G_CALLBACK(+[](GtkWindow*, gpointer d) -> gboolean {
                         auto self = static_cast<IntEdLatexDialog*>(d);
                         /**
                          * dlg->getTextBuffer() may survive the dialog. When copying all of its content, the
                          * clipboard owns a ref to the GtkTextBuffer. We must disconnect the signal to avoid
                          * dereferencing `self` after its destruction
                          */
                         g_signal_handlers_disconnect_by_data(self->getTextBuffer(), self->texCtrl.get());
                         return false;  // Let the callback from PopupWindowWrapper delete the dialog
                     }),
                     this);

    g_signal_connect(this->getWindow(), "show", G_CALLBACK(+[](GtkWidget*, gpointer d) {
                         auto texCtrl = static_cast<LatexController*>(d);
                         if (!texCtrl->temporaryRender) {
                             // Trigger an asynchronous compilation if we are not using a preexisting TexImage
                             // Keep this after popup.show() so that if an error message is to be displayed (e.g.
                             // missing Tex executable), it'll appear on top of the LatexDialog.
                             LatexController::handleTexChanged(texCtrl);
                         }
                     }),
                     texCtrl.get());
}

IntEdLatexDialog::~IntEdLatexDialog() {
    if (this->cssProviderInstalled) {
        if (GdkDisplay* display = gdk_display_get_default()) {
            gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(this->cssProvider.get()));
        }
    }
}


auto IntEdLatexDialog::getTextBuffer() -> GtkTextBuffer* { return this->textBuffer; }

auto IntEdLatexDialog::getBufferContents() -> std::string {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(this->textBuffer, &start, &end);
    auto content =
            xoj::util::OwnedCString::assumeOwnership(gtk_text_buffer_get_text(this->textBuffer, &start, &end, false));
    return content.get();
}

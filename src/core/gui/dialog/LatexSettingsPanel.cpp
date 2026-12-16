#include "LatexSettingsPanel.h"

#include <fstream>   // for ifstream, basic_istream
#include <iterator>  // for istreambuf_iterator, ope...
#include <mutex>     // for call_once, once_flag
#include <string>    // for allocator, string
#include <variant>   // for get_if

#include <adwaita.h>
#include <gio/gio.h>      // for GSubprocess, g_subproces...
#include <glib-object.h>  // for g_object_unref, g_object...
#include <glib.h>         // for g_error_free, GError
#include <pango/pango.h>  // for pango_font_description_*

#include "config-features.h"  // for ENABLE_GTK_SOURCEVIEW
#ifdef ENABLE_GTK_SOURCEVIEW
#include <gtksourceview/gtksource.h>  // for gtk_source_style_scheme_...
#endif

#include "control/latex/LatexGenerator.h"    // for LatexGenerator::GenError
#include "control/settings/LatexSettings.h"  // for LatexSettings
#include "gui/Builder.h"
#include "gui/dialog/XojOpenDlg.h"
#include "model/Font.h"              // for XojFont
#include "util/Color.h"              // for Color
#include "util/PathUtil.h"           // for fromGFile, getTmpDir...
#include "util/PlaceholderString.h"  // for PlaceholderString
#include "util/XojMsgBox.h"
#include "util/i18n.h"  // for FS, _F, _
#include "util/raii/CStringWrapper.h"
#include "util/raii/GLibGuards.h"
#include "util/raii/GObjectSPtr.h"

#include "filesystem.h"  // for path, is_regular_file

class GladeSearchpath;

constexpr auto UI_FILE = "latexSettings.ui";
constexpr auto UI_PANEL_NAME = "latexSettingsPanel";

LatexSettingsPanel::LatexSettingsPanel(GladeSearchpath* gladeSearchPath):
        builder(gladeSearchPath, UI_FILE),
        panel(builder.get(UI_PANEL_NAME)),
        cbAutoDepCheck(builder.get("latexSettingsRunCheck")),
        cbUseSystemFont(builder.get("cbUseSystemFont")),
        templateFileRow(builder.get("latexSettingsTemplateFile")) {

    g_signal_connect_swapped(builder.get("latexSettingsTestBtn"), "clicked",
                             G_CALLBACK(+[](LatexSettingsPanel* self) { self->checkDeps(); }), this);
    g_signal_connect_swapped(this->cbUseSystemFont, "notify::active",
                             G_CALLBACK(+[](LatexSettingsPanel* self) { self->updateWidgetSensitivity(); }), this);
    g_signal_connect_swapped(builder.get("cbUseExternalEditor"), "notify::active",
                             G_CALLBACK(+[](LatexSettingsPanel* self) { self->updateWidgetSensitivity(); }), this);

    g_signal_connect(templateFileRow, "activated", G_CALLBACK(+[](AdwActionRow* btn, gpointer d) {
                         auto* self = static_cast<LatexSettingsPanel*>(d);
                         xoj::OpenDlg::showOpenTexDialog(
                                 GTK_WINDOW(gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_WINDOW)),
                                 self->latexTemplateFile,
                                 [self, alive = self->aliveFlag.token()](fs::path p) {
                                     if (!alive) {
                                         return;
                                     }
                                     self->setTemplateFile(std::move(p));
                                 });
                     }),
                     this);

#ifdef ENABLE_GTK_SOURCEVIEW
    static std::once_flag sourceInitFlag;
    std::call_once(sourceInitFlag, []() { gtk_source_init(); });

    GtkBox* themeSelectionBox = GTK_BOX(builder.get("bxThemeSelectionContainer"));
    this->sourceViewThemeSelector = gtk_source_style_scheme_chooser_button_new();
    gtk_box_append(themeSelectionBox, sourceViewThemeSelector);

#else
    this->sourceViewThemeSelector = nullptr;

    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(builder.get("bxGtkSourceviewSettings")),
                                          _("GtkSourceView was disabled when building Xournal++! "
                                            "Some options will not be available."));
#endif
}

LatexSettingsPanel::~LatexSettingsPanel() {
    aliveFlag.invalidate();
    cancelDepCheck();
}

void LatexSettingsPanel::cancelDepCheck() {
    if (depCheckCancellable) {
        g_cancellable_cancel(depCheckCancellable.get());
        depCheckCancellable.reset();
    }
    if (depCheckProc) {
        g_subprocess_force_exit(depCheckProc.get());
        depCheckProc.reset();
    }
}

void LatexSettingsPanel::load(const LatexSettings& settings) {
    adw_switch_row_set_active(ADW_SWITCH_ROW(this->cbAutoDepCheck), settings.autoCheckDependencies);
    gtk_editable_set_text(GTK_EDITABLE(builder.get("latexDefaultEntry")), settings.defaultText.c_str());
    if (!settings.globalTemplatePath.empty()) {
        setTemplateFile(settings.globalTemplatePath);
    }
    gtk_editable_set_text(GTK_EDITABLE(builder.get("latexSettingsGenCmd")), settings.genCmd.c_str());


#ifdef ENABLE_GTK_SOURCEVIEW
    std::string themeId = settings.sourceViewThemeId;
    GtkSourceStyleSchemeManager* themeManager = gtk_source_style_scheme_manager_get_default();
    GtkSourceStyleScheme* theme = gtk_source_style_scheme_manager_get_scheme(themeManager, themeId.c_str());

    if (theme) {
        gtk_source_style_scheme_chooser_set_style_scheme(GTK_SOURCE_STYLE_SCHEME_CHOOSER(this->sourceViewThemeSelector),
                                                         theme);
    }
#endif

    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbShowLineNumbers")), settings.sourceViewShowLineNumbers);
    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbAutoIndent")), settings.sourceViewAutoIndent);
    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbSyntaxHighlight")), settings.sourceViewSyntaxHighlight);

    // Editor font
    std::string editorFontDescription{settings.editorFont.asString()};
    PangoFontDescription* fontDesc = pango_font_description_from_string(editorFontDescription.c_str());
    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(builder.get("selBtnEditorFont")), fontDesc);
    pango_font_description_free(fontDesc);

    // Should we use the custom editor font?
    adw_switch_row_set_active(ADW_SWITCH_ROW(this->cbUseSystemFont), !settings.useCustomEditorFont);

    // Editor word wrap.
    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbWordWrap")), settings.editorWordWrap);

    // External editor
    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbUseExternalEditor")), settings.useExternalEditor);
    adw_switch_row_set_active(ADW_SWITCH_ROW(builder.get("cbExternalEditorAutoConfirm")),
                                settings.externalEditorAutoConfirm);
    gtk_editable_set_text(GTK_EDITABLE(builder.get("latexExternalEditorCmd")), settings.externalEditorCmd.c_str());
    gtk_editable_set_text(GTK_EDITABLE(builder.get("latexTemporaryFileExt")), settings.temporaryFileExt.c_str());

    this->updateWidgetSensitivity();
}

void LatexSettingsPanel::save(LatexSettings& settings) {
    settings.autoCheckDependencies = adw_switch_row_get_active(ADW_SWITCH_ROW(this->cbAutoDepCheck));
    settings.defaultText = gtk_editable_get_text(GTK_EDITABLE(builder.get("latexDefaultEntry")));
    settings.globalTemplatePath = latexTemplateFile;
    settings.genCmd = gtk_editable_get_text(GTK_EDITABLE(builder.get("latexSettingsGenCmd")));

#ifdef ENABLE_GTK_SOURCEVIEW
    GtkSourceStyleScheme* theme = gtk_source_style_scheme_chooser_get_style_scheme(
            GTK_SOURCE_STYLE_SCHEME_CHOOSER(this->sourceViewThemeSelector));
    if (theme) {
        settings.sourceViewThemeId = gtk_source_style_scheme_get_id(theme);
    }
#endif

    settings.sourceViewShowLineNumbers =
            adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbShowLineNumbers")));
    settings.sourceViewAutoIndent = adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbAutoIndent")));
    settings.sourceViewSyntaxHighlight =
            adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbSyntaxHighlight")));

    auto* fontSelector = GTK_FONT_DIALOG_BUTTON(builder.get("selBtnEditorFont"));
    if (const PangoFontDescription* fontDesc = gtk_font_dialog_button_get_font_desc(fontSelector)) {
        auto fontStr = xoj::util::OwnedCString::assumeOwnership(pango_font_description_to_string(fontDesc));
        settings.editorFont = fontStr.get();
    }
    settings.useCustomEditorFont = !adw_switch_row_get_active(ADW_SWITCH_ROW(this->cbUseSystemFont));
    settings.editorWordWrap = adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbWordWrap")));

    settings.useExternalEditor = adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbUseExternalEditor")));
    settings.externalEditorAutoConfirm =
            adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbExternalEditorAutoConfirm")));
    settings.externalEditorCmd = gtk_editable_get_text(GTK_EDITABLE(builder.get("latexExternalEditorCmd")));
    settings.temporaryFileExt = gtk_editable_get_text(GTK_EDITABLE(builder.get("latexTemporaryFileExt")));
}

void LatexSettingsPanel::checkDeps() {
    cancelDepCheck();

    LatexSettings settings;
    this->save(settings);
    std::string msg;
    bool fail = false;

    if (fs::is_regular_file(settings.globalTemplatePath)) {
        // Assume the file is encoded as UTF-8 (open in binary mode to avoid surprises)
        std::ifstream is(settings.globalTemplatePath, std::ios_base::binary);
        if (!is.is_open()) {
            msg = FS(_F("Unable to open global template file at {1}. Does it exist?") %
                     settings.globalTemplatePath.u8string());
            fail = true;
        } else {
            std::string templ(std::istreambuf_iterator<char>(is), {});
            std::string sample = LatexGenerator::templateSub(settings.defaultText, templ, Colors::black);
            fs::path tmpDir = Util::getTmpDirSubfolder("tex");
            auto result = LatexGenerator(settings).asyncRun(tmpDir, sample);
            if (auto* rawProc = std::get_if<GSubprocess*>(&result)) {
                struct DepCheckContext {
                    LatexSettingsPanel* panel;
                    xoj::util::AliveToken alive;
                    xoj::util::GObjectSPtr<GCancellable> cancellable;
                    fs::path tmpDir;
                };

                depCheckProc.reset(*rawProc, xoj::util::adopt);
                depCheckCancellable.reset(g_cancellable_new(), xoj::util::adopt);
                auto* ctx = new DepCheckContext{this, aliveFlag.token(), depCheckCancellable, std::move(tmpDir)};
                g_subprocess_wait_check_async(
                        depCheckProc.get(), depCheckCancellable.get(),
                        +[](GObject* source, GAsyncResult* res, gpointer userData) {
                            std::unique_ptr<DepCheckContext> ctx(static_cast<DepCheckContext*>(userData));
                            xoj::util::GErrorGuard err{};
                            const bool ok =
                                    g_subprocess_wait_check_finish(G_SUBPROCESS(source), res, xoj::util::out_ptr(err));
                            if (!ctx->alive || g_cancellable_is_cancelled(ctx->cancellable.get()) ||
                                (err && g_error_matches(err.get(), G_IO_ERROR, G_IO_ERROR_CANCELLED))) {
                                return;
                            }

                            LatexSettingsPanel* self = ctx->panel;
                            if (self->depCheckCancellable.get() == ctx->cancellable.get()) {
                                self->depCheckCancellable.reset();
                                self->depCheckProc.reset();
                            }

                            std::string resultMsg;
                            if (ok) {
                                resultMsg = _("Sample LaTeX file generated successfully.");
                            } else {
                                const char* errMsg = err ? err->message : _("Unknown error");
                                resultMsg = FS(_F("Error: {1}. Please check the contents of {2}") % errMsg %
                                               ctx->tmpDir.u8string());
                            }
                            XojMsgBox::showMessageToUser(
                                    GTK_WINDOW(gtk_widget_get_ancestor(self->panel, GTK_TYPE_WINDOW)), resultMsg,
                                    ok ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR);
                        },
                        ctx);
                return;
            } else if (auto* err = std::get_if<LatexGenerator::GenError>(&result)) {
                msg = err->message;
                fail = true;
            }
        }
    } else {
        msg = FS(_F("Error: {1} is not a regular file. Please check your LaTeX template file settings. ") %
                 settings.globalTemplatePath.u8string());
        fail = true;
    }

    XojMsgBox::showMessageToUser(GTK_WINDOW(gtk_widget_get_ancestor(panel, GTK_TYPE_WINDOW)), msg,
                                 fail ? GTK_MESSAGE_ERROR : GTK_MESSAGE_INFO);
}

void LatexSettingsPanel::updateWidgetSensitivity() {
    bool useSystemFont = adw_switch_row_get_active(ADW_SWITCH_ROW(this->cbUseSystemFont));

    // Only select a custom font if we're not using the system's.
    gtk_widget_set_sensitive(builder.get("boxCustomFontOptions"), !useSystemFont);

#ifndef ENABLE_GTK_SOURCEVIEW
    gtk_widget_set_sensitive(builder.get("bxGtkSourceviewSettings"), false);
#endif

    auto useExternalEditor = adw_switch_row_get_active(ADW_SWITCH_ROW(builder.get("cbUseExternalEditor")));
    gtk_widget_set_sensitive(builder.get("cbExternalEditorAutoConfirm"), useExternalEditor);
    gtk_widget_set_sensitive(builder.get("latexExternalEditorCmd"), useExternalEditor);
    gtk_widget_set_sensitive(builder.get("latexTemporaryFileExt"), useExternalEditor);
}

void LatexSettingsPanel::setTemplateFile(fs::path p) {
    gtk_label_set_text(GTK_LABEL(builder.get("lbTemplateFile")), char_cast(p.u8string()).data());
    gtk_widget_set_tooltip_text(GTK_WIDGET(builder.get("lbTemplateFile")), char_cast(p.u8string()).data());
    latexTemplateFile = std::move(p);
}

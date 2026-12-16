#include "LinkDialog.h"

#include <algorithm>
#include <cctype>

#include <pango/pango.h>

#include "control/Control.h"           // for Control
#include "gui/Builder.h"               // for Builder
#include "gui/GladeSearchpath.h"       // for GladeSearchPath
#include "util/i18n.h"                 // for _
#include "util/glib_casts.h"           // for wrap_for_g_callback_v
#include "util/raii/CStringWrapper.h"  // for OwnedCString

constexpr auto UI_FILE = "linkDialog.ui";
constexpr auto UI_DIALOG_NAME = "linkDialog";

// Matches item order in linkDialog.ui (cbLinkPrefix):
// 0: http://, 1: https://, 2: mailto:, 3: file://, 4: <custom>
static URLPrefix indexToPrefix(guint idx) {
    switch (idx) {
        case 0:
            return URLPrefix::HTTP;
        case 1:
            return URLPrefix::HTTPS;
        case 2:
            return URLPrefix::MAILTO;
        case 3:
            return URLPrefix::FILE;
        case 4:
        default:
            return URLPrefix::NONE;
    }
}

static guint prefixToIndex(URLPrefix prefix) {
    switch (prefix) {
        case URLPrefix::HTTP:
            return 0;
        case URLPrefix::HTTPS:
            return 1;
        case URLPrefix::MAILTO:
            return 2;
        case URLPrefix::FILE:
            return 3;
        case URLPrefix::NONE:
        default:
            return 4;
    }
}

static std::string prefixToString(URLPrefix prefix) {
    switch (prefix) {
        case URLPrefix::HTTP:
            return "http://";
        case URLPrefix::HTTPS:
            return "https://";
        case URLPrefix::MAILTO:
            return "mailto:";
        case URLPrefix::FILE:
            return "file://";
        case URLPrefix::NONE:
        default:
            return "";
    }
}

static void okButtonClicked(GtkButton*, LinkDialog* dialog) { dialog->okButtonPressed(); }
static void layoutToggledLeft(GtkButton*, LinkDialog* dialog) { dialog->layoutToggled(TextAlignment::LEFT); };
static void layoutToggledCenter(GtkButton*, LinkDialog* dialog) { dialog->layoutToggled(TextAlignment::CENTER); };
static void layoutToggledRight(GtkButton*, LinkDialog* dialog) { dialog->layoutToggled(TextAlignment::RIGHT); };
static void urlPrefixChangedClb(GObject* source, GParamSpec*, LinkDialog* dialog) {
    dialog->urlPrefixChanged(ADW_COMBO_ROW(source));
};

LinkDialog::LinkDialog(Control* control, std::function<void(LinkDialog*)> callbackOK,
                       std::function<void()> callbackCancel):
        callbackOK(std::move(callbackOK)), callbackCancel(std::move(callbackCancel)) {

    Builder builder(control->getGladeSearchPath(), UI_FILE);

    this->linkDialog.reset(GTK_WINDOW(builder.get(UI_DIALOG_NAME)));

    this->textInput = GTK_TEXT_VIEW(builder.get("inpLinkEditText"));
    this->urlInput = ADW_ENTRY_ROW(builder.get("inpLinkEditURL"));
    this->destinationGroup = ADW_PREFERENCES_GROUP(builder.get("groupDestination"));
    this->styleRow = ADW_EXPANDER_ROW(builder.get("rowTextStyle"));
    this->windowTitle = ADW_WINDOW_TITLE(builder.get("windowTitle"));
    this->okButton = GTK_BUTTON(builder.get("btOk"));

    this->fontButton = GTK_FONT_DIALOG_BUTTON(builder.get("btnFontChooser"));

    this->layoutLeft = GTK_TOGGLE_BUTTON(builder.get("btnLeftLayout"));
    this->layoutCenter = GTK_TOGGLE_BUTTON(builder.get("btnCenterLayout"));
    this->layoutRight = GTK_TOGGLE_BUTTON(builder.get("btnRightLayout"));

    this->linkTypeChooser = ADW_COMBO_ROW(builder.get("cbLinkPrefix"));
    this->urlPrefixChanged(this->linkTypeChooser);

    g_signal_connect(G_OBJECT(okButton), "clicked", xoj::util::wrap_for_g_callback_v<okButtonClicked>, this);

    // Enter adds a line break in the text field: Ctrl+Enter inserts the link from there
    auto* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType state,
                                    gpointer data) -> gboolean {
                         if ((state & gtk_accelerator_get_default_mod_mask()) == GDK_CONTROL_MASK &&
                             (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_ISO_Enter)) {
                             static_cast<LinkDialog*>(data)->okButtonPressed();
                             return true;
                         }
                         return false;
                     }),
                     this);
    gtk_widget_add_controller(GTK_WIDGET(this->textInput), keys);

    g_signal_connect_swapped(this->fontButton, "notify::font-desc", G_CALLBACK(+[](LinkDialog* self) { self->updateStyleSummary(); }),
                             this);
    this->updateStyleSummary();
    gtk_window_set_focus(this->linkDialog.get(), GTK_WIDGET(this->textInput));

    g_signal_connect(G_OBJECT(layoutLeft), "clicked", xoj::util::wrap_for_g_callback_v<layoutToggledLeft>, this);
    g_signal_connect(G_OBJECT(layoutCenter), "clicked", xoj::util::wrap_for_g_callback_v<layoutToggledCenter>, this);
    g_signal_connect(G_OBJECT(layoutRight), "clicked", xoj::util::wrap_for_g_callback_v<layoutToggledRight>, this);

    g_signal_connect(G_OBJECT(linkTypeChooser), "notify::selected", G_CALLBACK(urlPrefixChangedClb), this);

    // Typing or pasting a full address ("https://...") picks the matching link type
    g_signal_connect_swapped(this->urlInput, "changed", G_CALLBACK(+[](LinkDialog* self) {
                                 if (self->updatingUrl) {
                                     return;
                                 }
                                 std::string url = gtk_editable_get_text(GTK_EDITABLE(self->urlInput));
                                 URLPrefix prefix = self->identifyAndShortenURL(url);
                                 if (prefix != URLPrefix::NONE) {
                                     self->updatingUrl = true;
                                     adw_combo_row_set_selected(self->linkTypeChooser, prefixToIndex(prefix));
                                     gtk_editable_set_text(GTK_EDITABLE(self->urlInput), url.c_str());
                                     gtk_editable_set_position(GTK_EDITABLE(self->urlInput), -1);
                                     self->updatingUrl = false;
                                 }
                             }),
                             this);
}

LinkDialog::~LinkDialog() {
    if (!this->confirmed && this->callbackCancel) {
        this->callbackCancel();
    }
}

void LinkDialog::preset(XojFont font, std::string text, std::string url, TextAlignment layout) {
    GtkTextBuffer* textBuffer = gtk_text_view_get_buffer(this->textInput);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(textBuffer, &start, &end);
    gtk_text_buffer_insert(textBuffer, &start, text.c_str(), static_cast<int>(text.length()));
    gtk_text_view_set_buffer(this->textInput, textBuffer);
    URLPrefix prefix = this->identifyAndShortenURL(url);
    this->updatingUrl = true;
    adw_combo_row_set_selected(this->linkTypeChooser, prefixToIndex(prefix));
    gtk_editable_set_text(GTK_EDITABLE(this->urlInput), url.c_str());
    this->updatingUrl = false;
    if (!text.empty()) {
        gtk_window_set_focus(this->linkDialog.get(), GTK_WIDGET(this->urlInput));
    }
    // Editing an existing link
    adw_window_title_set_title(this->windowTitle, _("Edit link"));
    gtk_window_set_title(this->linkDialog.get(), _("Edit link"));
    gtk_button_set_label(this->okButton, _("Apply"));
    std::string fontName = font.getName() + " " + std::to_string(font.getSize());
    PangoFontDescription* fontDesc = pango_font_description_from_string(fontName.c_str());
    gtk_font_dialog_button_set_font_desc(this->fontButton, fontDesc);
    pango_font_description_free(fontDesc);
    this->layoutToggled(layout);
}

std::string LinkDialog::getText() { return this->linkText; }

std::string LinkDialog::getURL() {
    URLPrefix prefix = indexToPrefix(adw_combo_row_get_selected(this->linkTypeChooser));
    return prefixToString(prefix) + this->linkURL;
}

void LinkDialog::okButtonPressed() {
    GtkTextBuffer* text = gtk_text_view_get_buffer(this->textInput);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(text, &start, &end);
    auto ownedText = xoj::util::OwnedCString::assumeOwnership(gtk_text_buffer_get_text(text, &start, &end, TRUE));
    this->linkText = std::string(ownedText.get());
    if (!this->isTextValid(this->linkText)) {
        this->linkText = "Link";
    }

    this->linkURL = std::string(gtk_editable_get_text(GTK_EDITABLE(this->urlInput)));
    if (!this->isUrlValid(this->linkURL)) {
        this->linkURL = PLACEHOLDER_HTTPS;
    }
    this->confirmed = true;
    if (this->callbackOK) {
        this->callbackOK(this);
    }
    gtk_window_close(this->linkDialog.get());
}

bool LinkDialog::isTextValid(const std::string& text) {
    return !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isblank(c); });
}

bool LinkDialog::isUrlValid(const std::string& url) { return !url.empty(); }

void LinkDialog::layoutToggled(TextAlignment layout) {
    this->layout = layout;
    gtk_toggle_button_set_active(this->layoutLeft, layout == TextAlignment::LEFT);
    gtk_toggle_button_set_active(this->layoutCenter, layout == TextAlignment::CENTER);
    gtk_toggle_button_set_active(this->layoutRight, layout == TextAlignment::RIGHT);
    this->updateStyleSummary();
}

void LinkDialog::updateStyleSummary() {
    std::string summary;
    if (const PangoFontDescription* fontDesc = gtk_font_dialog_button_get_font_desc(this->fontButton)) {
        auto font = xoj::util::OwnedCString::assumeOwnership(pango_font_description_to_string(fontDesc));
        summary = font.get();
    }
    const char* alignment = this->layout == TextAlignment::CENTER ? _("Center") :
                            this->layout == TextAlignment::RIGHT  ? _("Align right") :
                                                                    _("Align left");
    if (!summary.empty()) {
        summary += ", ";
    }
    summary += alignment;
    adw_expander_row_set_subtitle(this->styleRow, summary.c_str());
}

TextAlignment LinkDialog::getLayout() { return this->layout; }

XojFont LinkDialog::getFont() {
    if (const PangoFontDescription* fontDesc = gtk_font_dialog_button_get_font_desc(this->fontButton)) {
        auto font = xoj::util::OwnedCString::assumeOwnership(pango_font_description_to_string(fontDesc));
        return XojFont(font.get());
    }
    return XojFont();
}

void LinkDialog::urlPrefixChanged(AdwComboRow* eventSource) {
    // AdwEntryRow has no placeholder: show the example in the group description instead
    URLPrefix prefix = indexToPrefix(adw_combo_row_get_selected(eventSource));
    const char* example = PLACEHOLDER_OTHER;
    switch (prefix) {
        case URLPrefix::NONE:
            example = PLACEHOLDER_OTHER;
            break;
        case URLPrefix::HTTP:
        case URLPrefix::HTTPS:
            example = PLACEHOLDER_HTTPS;
            break;
        case URLPrefix::MAILTO:
            example = PLACEHOLDER_MAIL;
            break;
        case URLPrefix::FILE:
            example = PLACEHOLDER_FILE;
            break;
        default:
            break;
    }
    const std::string desc = FS(_F("For example: {1}") % example);
    adw_preferences_group_set_description(this->destinationGroup, desc.c_str());
}

URLPrefix LinkDialog::identifyAndShortenURL(std::string& url) {
    if (url.rfind("https://", 0) == 0) {
        url = url.substr(8);
        return URLPrefix::HTTPS;
    } else if (url.rfind("http://", 0) == 0) {
        url = url.substr(7);
        return URLPrefix::HTTP;
    } else if (url.rfind("mailto:", 0) == 0) {
        url = url.substr(7);
        return URLPrefix::MAILTO;
    } else if (url.rfind("file://", 0) == 0) {
        url = url.substr(7);
        return URLPrefix::FILE;
    } else {
        return URLPrefix::NONE;
    }
}

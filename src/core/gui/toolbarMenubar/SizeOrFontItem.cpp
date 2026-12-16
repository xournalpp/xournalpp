#include "SizeOrFontItem.h"

#include <algorithm>  // for upper_bound
#include <array>      // for array
#include <cmath>      // for lround
#include <iterator>   // for prev
#include <utility>    // for move
#include <vector>     // for vector, erase

#include <pango/pango.h>

#include "control/ToolEnums.h"                // for TOOL_TEXT
#include "control/actions/ActionDatabase.h"  // for ActionDatabase
#include "gui/toolbarMenubar/ToolbarIcon.h"  // for newToolbarIcon
#include "util/GVariantTemplate.h"           // for getGVariantValue
#include "util/GtkUtil.h"                    // for setWidgetFollowActionEnabled
#include "util/i18n.h"                       // for _
#include "util/raii/GVariantSPtr.h"

namespace {
bool textEditing = false;
std::vector<GtkStack*> liveStacks;  // every size/font stack on screen; removed again when destroyed
void showPageForTool(GtkStack* stack, GAction* selectTool);
}  // namespace

namespace xoj::font {
void setTextEditing(bool editing) {
    if (textEditing == editing) {
        return;
    }
    textEditing = editing;
    for (GtkStack* stack: liveStacks) {
        showPageForTool(stack, G_ACTION(g_object_get_data(G_OBJECT(stack), "xopp-select-tool")));
    }
}

void stepSize(GAction* fontAction, int direction) {
    static constexpr std::array<int, 16> steps{6, 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 72};
    xoj::util::GVariantSPtr state(g_action_get_state(fontAction), xoj::util::adopt);
    const char* str = state ? g_variant_get_string(state.get(), nullptr) : nullptr;
    if (!str || !*str) {
        return;
    }
    PangoFontDescription* desc = pango_font_description_from_string(str);
    const int current = static_cast<int>(std::lround(pango_font_description_get_size(desc) / double(PANGO_SCALE)));
    int next = current;
    if (direction > 0) {
        auto it = std::upper_bound(steps.begin(), steps.end(), current);
        next = it == steps.end() ? steps.back() : *it;
    } else {
        auto it = std::lower_bound(steps.begin(), steps.end(), current);
        next = it == steps.begin() ? steps.front() : *std::prev(it);
    }
    if (next != current) {
        pango_font_description_set_size(desc, next * PANGO_SCALE);
        gchar* out = pango_font_description_to_string(desc);
        g_action_change_state(fontAction, g_variant_new_string(out));
        g_free(out);
    }
    pango_font_description_free(desc);
}
}  // namespace xoj::font

namespace {
constexpr const char* SIZES_PAGE = "sizes";
constexpr const char* FONT_PAGE = "font";

void showPageForTool(GtkStack* stack, GAction* selectTool) {
    xoj::util::GVariantSPtr state(g_action_get_state(selectTool), xoj::util::adopt);
    const bool text = textEditing || (state && getGVariantValue<ToolType>(state.get()) == TOOL_TEXT);
    gtk_stack_set_visible_child_name(stack, text ? FONT_PAGE : SIZES_PAGE);
}

GtkWidget* stepButton(const char* icon, const char* tooltip, GAction* fontAction, int direction) {
    GtkWidget* btn = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(btn, tooltip);
    gtk_widget_set_focus_on_click(btn, false);
    gtk_widget_add_css_class(btn, "flat");
    g_object_set_data(G_OBJECT(btn), "xopp-step", GINT_TO_POINTER(direction));
    g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer action) {
                         xoj::font::stepSize(G_ACTION(action),
                                             GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "xopp-step")));
                     }),
                     fontAction);
    xoj::util::gtk::setWidgetFollowActionEnabled(btn, fontAction);
    return btn;
}
}  // namespace

SizeOrFontItem::SizeOrFontItem(std::string id, ActionDatabase& db,
                               std::vector<std::unique_ptr<AbstractToolItem>> sizes,
                               std::unique_ptr<AbstractToolItem> font):
        AbstractToolItem(std::move(id), Category::TOOLS),
        sizes(std::move(sizes)),
        font(std::move(font)),
        selectTool(db.getAction(Action::SELECT_TOOL)),
        fontAction(db.getAction(Action::FONT)) {}

SizeOrFontItem::~SizeOrFontItem() = default;

auto SizeOrFontItem::getToolDisplayName() const -> std::string { return _("Tool size / text font"); }

auto SizeOrFontItem::getNewToolIcon() const -> GtkWidget* {
    return xoj::toolbar::newToolbarIcon("xopp-thickness-medium");
}

auto SizeOrFontItem::createItem(bool horizontal) -> xoj::util::WidgetSPtr {
    const auto orientation = horizontal ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
    GtkWidget* sizesBox = gtk_box_new(orientation, 0);
    for (auto& s: sizes) {
        auto w = s->createItem(horizontal);
        gtk_box_append(GTK_BOX(sizesBox), w.get());
    }
    if (!horizontal) {
        // A vertical toolbar has no room for a font name; the sizes stay, the font is on Ctrl+T.
        return xoj::util::WidgetSPtr(sizesBox, xoj::util::adopt);
    }

    GtkWidget* fontBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(fontBox, "size-or-font");
    gtk_widget_set_halign(fontBox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(fontBox, GTK_ALIGN_CENTER);
    GAction* fa = G_ACTION(fontAction.get());
    gtk_box_append(GTK_BOX(fontBox), stepButton("list-remove-symbolic", _("Smaller text ( [ )"), fa, -1));
    auto fontWidget = font->createItem(true);
    // The font dialog button wraps a GtkButton that takes the focus on click; keep the keyboard on the canvas.
    gtk_widget_set_focus_on_click(fontWidget.get(), false);
    for (GtkWidget* c = gtk_widget_get_first_child(fontWidget.get()); c; c = gtk_widget_get_next_sibling(c)) {
        gtk_widget_set_focus_on_click(c, false);
    }
    gtk_box_append(GTK_BOX(fontBox), fontWidget.get());
    gtk_box_append(GTK_BOX(fontBox), stepButton("list-add-symbolic", _("Larger text ( ] )"), fa, 1));

    GtkWidget* stack = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(stack), true);  // same width either way: the centered strip stays put
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 120);
    gtk_stack_add_named(GTK_STACK(stack), sizesBox, SIZES_PAGE);
    gtk_stack_add_named(GTK_STACK(stack), fontBox, FONT_PAGE);
    showPageForTool(GTK_STACK(stack), G_ACTION(selectTool.get()));
    g_object_set_data_full(G_OBJECT(stack), "xopp-select-tool", g_object_ref(selectTool.get()), g_object_unref);
    liveStacks.push_back(GTK_STACK(stack));
    g_object_weak_ref(
            G_OBJECT(stack),
            +[](gpointer, GObject* dead) { std::erase(liveStacks, reinterpret_cast<GtkStack*>(dead)); }, nullptr);
    g_signal_connect_object(selectTool.get(), "notify::state", G_CALLBACK(+[](GObject* action, GParamSpec*, gpointer s) {
                                showPageForTool(GTK_STACK(s), G_ACTION(action));
                            }),
                            stack, GConnectFlags(0));
    return xoj::util::WidgetSPtr(stack, xoj::util::adopt);
}

#include "MenuIndex.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include <glib.h>

#include "util/raii/GObjectSPtr.h"

namespace xoj::menu {
namespace {

std::string stripMnemonic(const char* s) {
    std::string out;
    for (const char* p = s; *p; ++p) {
        if (*p == '_') {
            if (p[1] == '_') {
                out += '_';
                ++p;
            }
            continue;
        }
        out += *p;
    }
    return out;
}

void walk(GMenuModel* model, const std::string& path, std::vector<MenuCommand>& out) {
    const int n = g_menu_model_get_n_items(model);
    for (int i = 0; i < n; ++i) {
        gchar* rawLabel = nullptr;
        g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_LABEL, "s", &rawLabel);
        std::string label = rawLabel ? stripMnemonic(rawLabel) : std::string();
        g_free(rawLabel);

        if (auto* section = g_menu_model_get_item_link(model, i, G_MENU_LINK_SECTION)) {
            walk(section, path, out);
            g_object_unref(section);
        }
        if (auto* sub = g_menu_model_get_item_link(model, i, G_MENU_LINK_SUBMENU)) {
            walk(sub, path.empty() ? label : path + " › " + label, out);
            g_object_unref(sub);
            continue;
        }

        gchar* action = nullptr;
        if (!g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_ACTION, "s", &action) || !action) {
            continue;
        }
        MenuCommand cmd;
        cmd.label = label;
        cmd.path = path;
        cmd.action = action;
        g_free(action);
        cmd.target.reset(g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, nullptr),
                         xoj::util::adopt);
        gchar* detailed = g_action_print_detailed_name(cmd.action.c_str(), cmd.target.get());
        cmd.detailedAction = detailed;
        g_free(detailed);
        cmd.order = out.size();
        if (!cmd.label.empty()) {
            out.emplace_back(std::move(cmd));
        }
    }
}

/// Splits "win.foo" into the action group and bare name.
GActionGroup* groupFor(GtkWindow* window, const std::string& action, std::string& name) {
    auto dot = action.find('.');
    if (dot == std::string::npos) {
        return nullptr;
    }
    name = action.substr(dot + 1);
    auto prefix = action.substr(0, dot);
    if (prefix == "win" && G_IS_ACTION_GROUP(window)) {
        return G_ACTION_GROUP(window);
    }
    if (prefix == "app") {
        if (auto* app = gtk_window_get_application(window)) {
            return G_ACTION_GROUP(app);
        }
    }
    return nullptr;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}  // namespace

std::vector<MenuCommand> collectMenuCommands(GMenuModel* model) {
    std::vector<MenuCommand> out;
    if (model) {
        walk(model, "", out);
    }
    return out;
}

std::vector<std::string> acceleratorToKeys(const char* accel) {
    std::vector<std::string> keys;
    guint key = 0;
    GdkModifierType mods{};
    if (!accel || !gtk_accelerator_parse(accel, &key, &mods)) {
        return keys;
    }
    if (mods & GDK_CONTROL_MASK) {
        keys.emplace_back("Ctrl");
    }
    if (mods & GDK_ALT_MASK) {
        keys.emplace_back("Alt");
    }
    if (mods & GDK_SUPER_MASK) {
        keys.emplace_back("Super");
    }
    // "?" already implies Shift on most layouts; keep Shift only for letters, digits and named keys.
    if ((mods & GDK_SHIFT_MASK) && !(key == GDK_KEY_question || key == GDK_KEY_plus)) {
        keys.emplace_back("Shift");
    }
    if (key != 0) {
        gchar* label = gtk_accelerator_get_label(key, static_cast<GdkModifierType>(0));
        std::string s = label ? label : "";
        g_free(label);
        if (s.size() == 1) {
            s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
        }
        keys.emplace_back(std::move(s));
    }
    return keys;
}

std::vector<std::string> acceleratorKeys(GtkApplication* app, const std::string& detailedAction) {
    if (!app) {
        return {};
    }
    gchar** accels = gtk_application_get_accels_for_action(app, detailedAction.c_str());
    std::vector<std::string> keys;
    if (accels && accels[0]) {
        keys = acceleratorToKeys(accels[0]);
    }
    g_strfreev(accels);
    return keys;
}

bool isCommandEnabled(GtkWindow* window, const MenuCommand& cmd) {
    std::string name;
    GActionGroup* group = groupFor(window, cmd.action, name);
    return group && g_action_group_has_action(group, name.c_str()) &&
           g_action_group_get_action_enabled(group, name.c_str());
}

bool isCommandChecked(GtkWindow* window, const MenuCommand& cmd) {
    std::string name;
    GActionGroup* group = groupFor(window, cmd.action, name);
    if (!group || !g_action_group_has_action(group, name.c_str())) {
        return false;
    }
    GVariant* state = g_action_group_get_action_state(group, name.c_str());
    if (!state) {
        return false;
    }
    bool checked = false;
    if (cmd.target) {
        checked = g_variant_equal(state, cmd.target.get());
    } else if (g_variant_is_of_type(state, G_VARIANT_TYPE_BOOLEAN)) {
        checked = g_variant_get_boolean(state);
    }
    g_variant_unref(state);
    return checked;
}

void activateCommand(GtkWindow* window, const MenuCommand& cmd) {
    gtk_widget_activate_action_variant(GTK_WIDGET(window), cmd.action.c_str(), cmd.target.get());
}

GtkWidget* makeKeyCaps(const std::vector<std::string>& keys) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (const auto& k: keys) {
        GtkWidget* cap = gtk_label_new(k.c_str());
        gtk_widget_add_css_class(cap, "keycap");
        gtk_box_append(GTK_BOX(box), cap);
    }
    return box;
}

int fuzzyScore(const std::string& query, const std::string& text) {
    const std::string q = lower(query);
    const std::string t = lower(text);
    if (q.empty()) {
        return 0;
    }
    // Every whitespace-separated token must appear; contiguous and word-start hits score higher.
    int score = 0;
    size_t start = 0;
    while (start < q.size()) {
        size_t end = q.find(' ', start);
        std::string tok = q.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? q.size() : end + 1;
        if (tok.empty()) {
            continue;
        }
        size_t pos = t.find(tok);
        if (pos != std::string::npos) {
            score += 100 + static_cast<int>(tok.size()) * 4;
            if (pos == 0 || !std::isalnum(static_cast<unsigned char>(t[pos - 1]))) {
                score += 40;
            }
            continue;
        }
        // Subsequence fallback ("expdf" -> "Export as PDF").
        size_t ti = 0;
        int gaps = 0;
        for (char c: tok) {
            size_t found = t.find(c, ti);
            if (found == std::string::npos) {
                return -1;
            }
            gaps += static_cast<int>(found - ti);
            ti = found + 1;
        }
        score += std::max(1, 60 - gaps);
    }
    return score;
}

}  // namespace xoj::menu

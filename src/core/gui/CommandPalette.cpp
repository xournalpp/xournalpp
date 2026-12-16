#include "CommandPalette.h"

#include <algorithm>
#include <cstring>
#include <string>

#include <glib/gi18n.h>

#include "gui/inputdevices/BareKeyShortcuts.h"

namespace {
constexpr const char* INDEX_KEY = "xopp-command-index";

/// Most recently run commands (detailed action names), newest first. Kept for the session.
std::vector<std::string>& recentCommands() {
    static std::vector<std::string> recent;
    return recent;
}

/// Words people search for that the menu label does not contain (task words, not translations).
auto aliasesFor(const xoj::menu::MenuCommand& c) -> std::string {
    const auto& a = c.action;
    if (a == "win.new-page-before" || a == "win.new-page-after" || a == "win.new-page-at-end" ||
        a == "win.duplicate-page") {
        return "insert add page";
    }
    if (a == "win.export-as-pdf") {
        return "save pdf";
    }
    if (a == "win.open-file-at") {
        return "reopen recent open";  // the files themselves, not "Clear list" or "Dismiss"
    }
    return {};
}

auto tokenCount(const std::string& q) -> int {
    int n = 0;
    bool inTok = false;
    for (char ch: q) {
        if (ch == ' ') {
            inTok = false;
        } else if (!inTok) {
            inTok = true;
            ++n;
        }
    }
    return n;
}

auto isRecentFileEntry(const xoj::menu::MenuCommand& c) -> bool {
    return c.action == "win.open-file-at" || c.action == "win.remove-file-at" ||
           c.action == "win.clear-recent-files";
}

auto rowIndex(GtkListBoxRow* row) -> int {
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), INDEX_KEY)) - 1;
}
}  // namespace

CommandPalette::CommandPalette(GtkWindow* window, GtkWidget* anchor, std::function<GMenuModel*()> model,
                               std::function<void()> onClosed):
        window(window), model(std::move(model)), onClosed(std::move(onClosed)) {
    popover = gtk_popover_new();
    gtk_widget_add_css_class(popover, "command-palette");
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), false);
    gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
    gtk_widget_set_parent(popover, anchor);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(box, 520, -1);

    entry = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(entry), _("Type a command"));
    gtk_widget_set_margin_start(entry, 6);
    gtk_widget_set_margin_end(entry, 6);
    gtk_widget_set_margin_top(entry, 6);
    gtk_widget_set_margin_bottom(entry, 6);
    gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Command palette"), -1);
    gtk_box_append(GTK_BOX(box), entry);

    list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_BROWSE);
    // Own class, not "navigation-sidebar": desktop themes restyle that one (e.g. a selected-row colour equal to
    // the popover background), which made the keyboard selection invisible.
    gtk_widget_add_css_class(list, "command-list");
    gtk_list_box_set_filter_func(
            GTK_LIST_BOX(list),
            +[](GtkListBoxRow* row, gpointer self) -> gboolean {
                auto* p = static_cast<CommandPalette*>(self);
                int i = rowIndex(row);
                return i >= 0 && i < static_cast<int>(p->scores.size()) && p->scores[i] >= 0;
            },
            this, nullptr);
    gtk_list_box_set_sort_func(
            GTK_LIST_BOX(list),
            +[](GtkListBoxRow* a, GtkListBoxRow* b, gpointer self) -> int {
                auto* p = static_cast<CommandPalette*>(self);
                int ia = rowIndex(a), ib = rowIndex(b);
                if (ia < 0 || ib < 0 || ia >= static_cast<int>(p->scores.size()) ||
                    ib >= static_cast<int>(p->scores.size())) {
                    return 0;
                }
                if (p->scores[ia] != p->scores[ib]) {
                    return p->scores[ib] - p->scores[ia];
                }
                return ia - ib;
            },
            this, nullptr);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer self) {
                         static_cast<CommandPalette*>(self)->activateRow(row);
                     }),
                     this);

    scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroller), true);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroller), 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), list);
    gtk_box_append(GTK_BOX(box), scroller);

    empty = gtk_label_new(_("No matching command"));
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 18);
    gtk_widget_set_margin_bottom(empty, 18);
    gtk_widget_set_visible(empty, false);
    gtk_box_append(GTK_BOX(box), empty);

    gtk_popover_set_child(GTK_POPOVER(popover), box);

    g_signal_connect(entry, "search-changed",
                     G_CALLBACK(+[](GtkSearchEntry*, gpointer self) { static_cast<CommandPalette*>(self)->refilter(); }),
                     this);
    g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkSearchEntry*, gpointer self) {
                         auto* p = static_cast<CommandPalette*>(self);
                         // Enter runs the selected row only; with no confident match nothing is preselected.
                         GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(p->list));
                         if (row && gtk_widget_get_child_visible(GTK_WIDGET(row))) {
                             p->activateRow(row);
                         }
                     }),
                     this);
    g_signal_connect(entry, "stop-search", G_CALLBACK(+[](GtkSearchEntry*, gpointer self) {
                         gtk_popover_popdown(GTK_POPOVER(static_cast<CommandPalette*>(self)->popover));
                     }),
                     this);

    GtkEventController* keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state,
                                    gpointer self) -> gboolean {
                         auto* p = static_cast<CommandPalette*>(self);
                         const bool ctrl = (state & GDK_CONTROL_MASK) != 0;
                         switch (keyval) {
                             case GDK_KEY_Down:
                             case GDK_KEY_KP_Down:
                                 p->moveSelection(1);
                                 return true;
                             case GDK_KEY_Up:
                             case GDK_KEY_KP_Up:
                                 p->moveSelection(-1);
                                 return true;
                             case GDK_KEY_Page_Down:
                                 p->moveSelection(8);
                                 return true;
                             case GDK_KEY_Page_Up:
                                 p->moveSelection(-8);
                                 return true;
                             case GDK_KEY_n:
                             case GDK_KEY_j:
                                 if (ctrl) {
                                     p->moveSelection(1);
                                     return true;
                                 }
                                 return false;
                             case GDK_KEY_p:
                             case GDK_KEY_k:
                                 if (ctrl) {
                                     p->moveSelection(-1);
                                     return true;
                                 }
                                 return false;
                             default:
                                 return false;
                         }
                     }),
                     this);
    // On the popover, not the entry: navigation keys work wherever focus sits inside the palette.
    gtk_widget_add_controller(popover, keys);

    g_signal_connect(popover, "closed", G_CALLBACK(+[](GtkPopover*, gpointer self) {
                         auto* p = static_cast<CommandPalette*>(self);
                         // Run after the popover is gone so dialogs and focus changes land on the main window.
                         // The source id is kept so the destructor can cancel it (activation may close the window).
                         if (p->closedIdleId) {
                             return;
                         }
                         p->closedIdleId = g_idle_add_once(
                                 +[](gpointer data) {
                                     auto* p = static_cast<CommandPalette*>(data);
                                     p->closedIdleId = 0;
                                     const auto* cmd = p->pending;
                                     p->pending = nullptr;
                                     if (p->onClosed) {
                                         p->onClosed();
                                     }
                                     if (cmd) {
                                         xoj::menu::activateCommand(p->window, *cmd);
                                     }
                                 },
                                 p);
                     }),
                     this);
}

CommandPalette::~CommandPalette() {
    if (popover) {
        // Unparenting a visible popover may emit "closed"; it must not queue work on a dying object.
        g_signal_handlers_disconnect_by_data(popover, this);
    }
    if (closedIdleId) {
        g_source_remove(closedIdleId);
        closedIdleId = 0;
    }
    if (popover) {
        gtk_widget_unparent(popover);
    }
}

bool CommandPalette::isOpen() const { return popover && gtk_widget_get_visible(popover); }

void CommandPalette::open() {
    if (isOpen()) {
        gtk_widget_grab_focus(entry);
        return;
    }
    pending = nullptr;
    rebuild();
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    refilter();
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_widget_grab_focus(entry);
}

void CommandPalette::rebuild() {
    // Commands come from the live menu model: dynamic submenus (recent files, toolbars, plugins) stay current.
    commands = xoj::menu::collectMenuCommands(model ? model() : nullptr);
    std::erase_if(commands, [&](const auto& c) {
        // "Dismiss" entries of the recent-files menu only make sense next to the file they belong to.
        return c.action == "win.command-palette" || c.action == "win.remove-file-at" ||
               !xoj::menu::isCommandEnabled(window, c);
    });
    scores.assign(commands.size(), 0);

    // Recent files read as "notes.xopp  ~/folder" instead of a path truncated at the front.
    for (auto& c: commands) {
        if (c.action == "win.open-file-at") {
            std::string label = c.label;
            if (auto dot = label.find(". "); dot != std::string::npos && dot < 4) {
                label = label.substr(dot + 2);
            }
            if (auto slash = label.rfind('/'); slash != std::string::npos) {
                // Same-name files in different folders must be told apart (and found by folder): show the
                // folder, with the home directory abbreviated, after "Recent file".
                std::string folder = label.substr(0, slash);
                if (const char* home = g_get_home_dir(); home && folder.starts_with(home)) {
                    folder = "~" + folder.substr(std::strlen(home));
                }
                c.path = std::string(_("Recent file")) + " · " + folder;
                c.label = label.substr(slash + 1);
            }
        }
    }

    while (GtkWidget* child = gtk_widget_get_first_child(list)) {
        gtk_list_box_remove(GTK_LIST_BOX(list), child);
    }

    GtkApplication* app = gtk_window_get_application(window);
    for (size_t i = 0; i < commands.size(); ++i) {
        const auto& cmd = commands[i];
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_margin_start(row, 6);
        gtk_widget_set_margin_end(row, 6);
        gtk_widget_set_margin_top(row, 3);
        gtk_widget_set_margin_bottom(row, 3);

        GtkWidget* check = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_widget_set_opacity(check, xoj::menu::isCommandChecked(window, cmd) ? 1.0 : 0.0);
        gtk_box_append(GTK_BOX(row), check);

        GtkWidget* label = gtk_label_new(cmd.label.c_str());
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_append(GTK_BOX(row), label);

        GtkWidget* path = gtk_label_new(cmd.path.c_str());
        gtk_label_set_xalign(GTK_LABEL(path), 0);
        gtk_label_set_ellipsize(GTK_LABEL(path), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(path, true);
        gtk_widget_add_css_class(path, "dim-label");
        gtk_widget_add_css_class(path, "caption");
        if (isRecentFileEntry(cmd)) {
            // Keep the distinguishing end of a long folder visible.
            gtk_label_set_ellipsize(GTK_LABEL(path), PANGO_ELLIPSIZE_START);
        }
        gtk_box_append(GTK_BOX(row), path);

        const auto accels = xoj::menu::acceleratorKeys(app, cmd.detailedAction);
        const auto bareKey = xoj::keys::bareKeyFor(cmd.action, cmd.target.get());
        if (!accels.empty() || bareKey.has_value()) {
            GtkWidget* caps = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
            if (!accels.empty()) {
                gtk_box_append(GTK_BOX(caps), xoj::menu::makeKeyCaps(accels));
            }
            // The bare key that does the same ("Pen  P"), next to the accelerator when there is one.
            if (bareKey) {
                if (!accels.empty()) {
                    GtkWidget* separator = gtk_label_new("/");
                    gtk_widget_add_css_class(separator, "dim-label");
                    gtk_box_append(GTK_BOX(caps), separator);
                }
                gtk_box_append(GTK_BOX(caps), xoj::menu::makeKeyCaps({*bareKey}));
            }
            gtk_box_append(GTK_BOX(row), caps);
        }

        gtk_list_box_append(GTK_LIST_BOX(list), row);
        GtkWidget* listRow = gtk_widget_get_parent(row);
        g_object_set_data(G_OBJECT(listRow), INDEX_KEY, GINT_TO_POINTER(static_cast<int>(i) + 1));
        std::string a11y = cmd.path.empty() ? cmd.label : cmd.label + ", " + cmd.path;
        gtk_accessible_update_property(GTK_ACCESSIBLE(listRow), GTK_ACCESSIBLE_PROPERTY_LABEL, a11y.c_str(), -1);
    }
}

void CommandPalette::refilter() {
    const std::string query = gtk_editable_get_text(GTK_EDITABLE(entry));
    for (size_t i = 0; i < commands.size(); ++i) {
        const auto& c = commands[i];
        // The label matters most; the menu path breaks ties and lets "view layout" find nested items.
        int s = xoj::menu::fuzzyScore(query, c.label);
        int sp = xoj::menu::fuzzyScore(query, c.path + " " + c.label);
        scores[i] = s >= 0 ? s * 2 : (sp >= 0 ? sp : -1);
        // Task aliases ("insert page", "reopen") rank like label hits, but only when every word is a real
        // substring: loose letter-by-letter matches against alias words would only add noise.
        if (const std::string aliases = aliasesFor(c); !aliases.empty() && !query.empty()) {
            const int sa = xoj::menu::fuzzyScore(query, c.label + " " + aliases);
            if (sa >= 100 * tokenCount(query)) {
                scores[i] = std::max(scores[i], sa * 2);
            }
        }
        if (query.empty()) {
            // Empty query: recently run commands first, then the menu in order; recent-file maintenance stays
            // out of the way until searched for.
            const auto& recent = recentCommands();
            auto it = std::find(recent.begin(), recent.end(), c.detailedAction);
            if (it != recent.end()) {
                scores[i] = 1000 - static_cast<int>(it - recent.begin());
            } else {
                scores[i] = isRecentFileEntry(c) ? -1 : 0;
            }
        }
    }
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(list));
    gtk_list_box_invalidate_sort(GTK_LIST_BOX(list));

    GtkListBoxRow* first = firstVisibleRow();
    gtk_widget_set_visible(empty, first == nullptr);
    gtk_widget_set_visible(scroller, first != nullptr);
    gtk_list_box_unselect_all(GTK_LIST_BOX(list));
    if (first) {
        // Preselect (so Enter runs it) only a confident match: a whole-word hit or a tight abbreviation like
        // "shw tlbr". A loose letter-by-letter match ("reopen" -> "very fine") is listed, not preselected;
        // Ctrl+N or Down still selects it.
        const int idx = rowIndex(first);
        const int tokens = std::max(1, tokenCount(query));
        const bool confident = query.empty() || (idx >= 0 && scores[static_cast<size_t>(idx)] >= 2 * 40 * tokens);
        if (confident) {
            gtk_list_box_select_row(GTK_LIST_BOX(list), first);
        }
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)), 0);
    }
}

GtkListBoxRow* CommandPalette::firstVisibleRow() const {
    // Row indices follow the sort order; filtered rows are not child-visible.
    for (int i = 0; GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i); ++i) {
        if (gtk_widget_get_child_visible(GTK_WIDGET(r))) {
            return r;
        }
    }
    return nullptr;
}

void CommandPalette::moveSelection(int delta) {
    std::vector<GtkListBoxRow*> visible;
    for (int i = 0; GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i); ++i) {
        if (gtk_widget_get_child_visible(GTK_WIDGET(r))) {
            visible.push_back(r);
        }
    }
    if (visible.empty()) {
        return;
    }
    GtkListBoxRow* cur = gtk_list_box_get_selected_row(GTK_LIST_BOX(list));
    auto it = std::find(visible.begin(), visible.end(), cur);
    int idx = it == visible.end() ? 0 : static_cast<int>(it - visible.begin()) + delta;
    idx = std::clamp(idx, 0, static_cast<int>(visible.size()) - 1);
    GtkListBoxRow* next = visible[static_cast<size_t>(idx)];
    gtk_list_box_select_row(GTK_LIST_BOX(list), next);

    // Keep the selection in view without moving keyboard focus out of the entry.
    graphene_point_t origin = GRAPHENE_POINT_INIT(0, 0);
    graphene_point_t p;
    if (gtk_widget_compute_point(GTK_WIDGET(next), list, &origin, &p)) {
        GtkAdjustment* adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
        const double h = gtk_widget_get_height(GTK_WIDGET(next));
        const double top = gtk_adjustment_get_value(adj);
        const double page = gtk_adjustment_get_page_size(adj);
        if (p.y < top) {
            gtk_adjustment_set_value(adj, p.y);
        } else if (p.y + h > top + page) {
            gtk_adjustment_set_value(adj, p.y + h - page);
        }
    }
}

void CommandPalette::activateRow(GtkListBoxRow* row) {
    int i = rowIndex(row);
    if (i < 0 || i >= static_cast<int>(commands.size())) {
        return;
    }
    pending = &commands[static_cast<size_t>(i)];
    auto& recent = recentCommands();
    std::erase(recent, pending->detailedAction);
    recent.insert(recent.begin(), pending->detailedAction);
    if (recent.size() > 8) {
        recent.resize(8);
    }
    gtk_popover_popdown(GTK_POPOVER(popover));
}

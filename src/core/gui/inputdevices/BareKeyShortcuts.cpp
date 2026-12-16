#include "BareKeyShortcuts.h"

#include <algorithm>
#include <array>
#include <string_view>

#include "control/Control.h"
#include "control/ToolHandler.h"
#include "control/actions/ActionDatabase.h"
#include "gui/MainWindow.h"
#include "gui/XournalView.h"
#include "gui/toolbarMenubar/SizeOrFontItem.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"
#include "util/i18n.h"

namespace xoj::keys {
namespace {

constexpr const char* GROUP_TOOLS = N_("Tools");
constexpr const char* GROUP_COLOR_SIZE = N_("Color & size");
constexpr const char* GROUP_WINDOW = N_("Window");

constexpr const char* ACTION_PREFIX = "win.";
constexpr gint64 NO_TARGET = -1;

enum class Kind {
    BARE,     ///< A key (or key range) without modifiers, dispatched by handleBareKey()
    ACCEL,    ///< Sheet row for the accelerator of `action`, which the sheet lists here instead of with its menu
    LITERAL,  ///< Row of the shortcut sheet for a key that triggers no action of its own
};

/// Inclusive range of keyvals (first == last for a single key). first == 0: unused.
struct KeySpan {
    guint first = 0;
    guint last = 0;
};

struct Entry;
using Handler = bool (*)(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);

/// One shortcut. Everything the dispatcher, the shortcut sheet and the command palette know about it is here.
struct Entry {
    Kind kind;
    const char* keyLabel;           ///< Key cap text. nullptr for ACCEL rows: the keys are the accelerators of `action`
    const char* description;        ///< N_()
    const char* group;              ///< N_()
    const char* action;             ///< Prefixed action name the key triggers (BARE) or the sheet row is about (ACCEL)
    gint64 target = NO_TARGET;      ///< uint64 target of the menu item the key stands for, or NO_TARGET
    std::array<KeySpan, 2> keys{};  ///< BARE: the keyvals handled (lowercase)
    bool allowShift = false;        ///< BARE: also accepted with Shift held (for keys that need Shift to be typed)
    bool hint = false;      ///< BARE: show the key in the command palette next to the menu command action+target
    Handler run = nullptr;  ///< BARE: what the key does
};

bool runTool(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runShape(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runColor(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runSize(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runFill(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runShortcutSheet(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);
bool runPickColor(Control* control, GtkWidget* canvas, const Entry& entry, guint keyval);

constexpr Entry toolKey(guint keyval, const char* label, const char* description, ToolType tool) {
    return {Kind::BARE, label, description, GROUP_TOOLS, "win.select-tool", tool, {KeySpan{keyval, keyval}},
            false,      true,  runTool};
}

/// Shapes are drawn with the pen: `action` is the boolean drawing-type action.
constexpr Entry shapeKey(guint keyval, const char* label, const char* description, const char* action) {
    return {Kind::BARE, label, description, GROUP_TOOLS, action, NO_TARGET, {KeySpan{keyval, keyval}},
            false,      true,  runShape};
}

constexpr Entry registry[] = {
        toolKey(GDK_KEY_v, "V", N_("Smart Select"), TOOL_SMART_SELECT),
        toolKey(GDK_KEY_g, "G", N_("Hand"), TOOL_HAND),
        toolKey(GDK_KEY_p, "P", N_("Freehand pen (leaves shapes)"), TOOL_PEN),
        toolKey(GDK_KEY_h, "H", N_("Highlighter"), TOOL_HIGHLIGHTER),
        toolKey(GDK_KEY_e, "E", N_("Eraser"), TOOL_ERASER),
        toolKey(GDK_KEY_t, "T", N_("Text"), TOOL_TEXT),
        toolKey(GDK_KEY_m, "M", N_("LaTeX"), TOOL_LATEX),
        toolKey(GDK_KEY_i, "I", N_("Image"), TOOL_IMAGE),
        toolKey(GDK_KEY_l, "L", N_("Laser Pointer"), TOOL_LASER_POINTER_PEN),
        shapeKey(GDK_KEY_r, "R", N_("Rectangle"), "win.tool-draw-rectangle"),
        shapeKey(GDK_KEY_o, "O", N_("Ellipse / Circle"), "win.tool-draw-ellipse"),
        shapeKey(GDK_KEY_a, "A", N_("Arrow"), "win.tool-draw-arrow"),
        {Kind::BARE,
         "1–0",
         N_("Select palette color"),
         GROUP_COLOR_SIZE,
         "win.tool-color",
         NO_TARGET,
         {KeySpan{GDK_KEY_0, GDK_KEY_9}},
         false,
         false,
         runColor},
        {Kind::BARE,
         "[ ]",
         N_("Smaller / larger tool size or text"),
         GROUP_COLOR_SIZE,
         "win.tool-size",
         NO_TARGET,
         {KeySpan{GDK_KEY_bracketleft, GDK_KEY_bracketleft}, KeySpan{GDK_KEY_bracketright, GDK_KEY_bracketright}},
         false,
         false,
         runSize},
        {Kind::BARE,
         "F",
         N_("Toggle fill"),
         GROUP_COLOR_SIZE,
         "win.tool-fill",
         NO_TARGET,
         {KeySpan{GDK_KEY_f, GDK_KEY_f}},
         false,
         true,
         runFill},

        {Kind::BARE,
         "C",
         N_("Pick color from page"),
         GROUP_COLOR_SIZE,
         "win.pick-color",
         NO_TARGET,
         {KeySpan{GDK_KEY_c, GDK_KEY_c}},
         false,
         true,
         runPickColor},

        {Kind::ACCEL, nullptr, N_("Command palette"), GROUP_WINDOW, "win.command-palette"},
        {Kind::ACCEL, nullptr, N_("Keyboard shortcuts"), GROUP_WINDOW, "win.show-shortcuts"},
        {Kind::BARE,
         "?",
         N_("Keyboard shortcuts (outside text)"),
         GROUP_WINDOW,
         "win.show-shortcuts",
         NO_TARGET,
         {KeySpan{GDK_KEY_question, GDK_KEY_question}},
         true,
         true,
         runShortcutSheet},
        {Kind::ACCEL, nullptr, N_("Main menu"), GROUP_WINDOW, "win.main-menu"},
        {Kind::LITERAL, "Esc", N_("Close popover or finish editing"), GROUP_WINDOW, nullptr},
};

bool matches(const Entry& entry, guint keyval) {
    return entry.kind == Kind::BARE && std::any_of(entry.keys.begin(), entry.keys.end(), [&](const KeySpan& span) {
               return span.first != 0 && keyval >= span.first && keyval <= span.last;
           });
}

/// "win.tool-draw-rectangle" -> Action::TOOL_DRAW_RECTANGLE
Action actionOf(const Entry& entry) {
    xoj_assert(std::string_view(entry.action).starts_with(ACTION_PREFIX));
    return Action_fromString(std::string_view(entry.action).substr(std::string_view(ACTION_PREFIX).size()))
            .value_or(Action::ENUMERATOR_COUNT);
}

bool runTool(Control* control, GtkWidget*, const Entry& entry, guint) {
    auto* actions = control->getActionDatabase();
    if (!actions->isActionEnabled(Action::SELECT_TOOL)) {
        return false;
    }
    const auto tool = static_cast<ToolType>(entry.target);
    actions->fireChangeActionState(Action::SELECT_TOOL, tool);
    if (tool == TOOL_PEN || tool == TOOL_HIGHLIGHTER) {
        // These keys return to freehand when a drawing mode is active.
        const Action shapeAction = xoj::tool::drawingTypeAction(control->getToolHandler()->getDrawingType());
        if (shapeAction != Action::ENUMERATOR_COUNT) {
            actions->fireChangeActionState(shapeAction, false);
        }
    }
    return true;
}

bool runShape(Control* control, GtkWidget*, const Entry& entry, guint) {
    auto* actions = control->getActionDatabase();
    if (!actions->isActionEnabled(Action::SELECT_TOOL)) {
        return false;
    }
    const Action shape = actionOf(entry);
    if (!actions->isActionEnabled(shape)) {
        actions->fireChangeActionState(Action::SELECT_TOOL, TOOL_PEN);
    }
    actions->fireChangeActionState(shape, true);
    return true;
}

bool runColor(Control* control, GtkWidget*, const Entry&, guint keyval) {
    auto* actions = control->getActionDatabase();
    if (!actions->isActionEnabled(Action::TOOL_COLOR)) {
        return false;
    }
    const auto& palette = control->getPalette();
    if (palette.size() == 0) {
        return false;
    }
    const auto index = (keyval - GDK_KEY_0 + 9) % 10;
    // Toolbar swatches also wrap for palettes with fewer than ten colors.
    actions->fireChangeActionState(Action::TOOL_COLOR, palette.getColorAt(index % palette.size()).getColor());
    return true;
}

bool runSize(Control* control, GtkWidget*, const Entry&, guint keyval) {
    auto* actions = control->getActionDatabase();
    auto* tools = control->getToolHandler();
    const int step = keyval == GDK_KEY_bracketright ? 1 : -1;
    if (tools->getToolType() == TOOL_TEXT && actions->isActionEnabled(Action::FONT)) {
        xoj::font::stepSize(G_ACTION(actions->getAction(Action::FONT).get()), step);
        return true;
    }
    if (actions->isActionEnabled(Action::TOOL_SIZE)) {
        const auto size =
                static_cast<ToolSize>(std::clamp(tools->getSize() + step, static_cast<int>(TOOL_SIZE_VERY_FINE),
                                                 static_cast<int>(TOOL_SIZE_VERY_THICK)));
        actions->fireChangeActionState(Action::TOOL_SIZE, size);
        return true;
    }
    return false;
}

bool runFill(Control* control, GtkWidget*, const Entry&, guint) {
    auto* actions = control->getActionDatabase();
    if (!actions->isActionEnabled(Action::TOOL_FILL)) {
        return false;
    }
    actions->fireChangeActionState(Action::TOOL_FILL, control->getToolHandler()->getFill() == -1);
    return true;
}

bool runPickColor(Control* control, GtkWidget*, const Entry&, guint) {
    control->beginColorPick();
    return true;
}

bool runShortcutSheet(Control*, GtkWidget* canvas, const Entry& entry, guint) {
    return gtk_widget_activate_action(canvas, entry.action, nullptr);
}

/// On a non-Latin layout (Cyrillic, Greek, Thai, ...) the translated keyval never matches a bare key. Look for the
/// key's first Latin keyval in the other layout groups, so that the physical key keeps working.
guint latinKeyvalForKeycode(GdkDisplay* display, guint keycode, int targetLevel, guint fallback) {
    GdkKeymapKey* keys = nullptr;
    guint* keyvals = nullptr;
    int count = 0;
    guint result = fallback;
    if (gdk_display_map_keycode(display, keycode, &keys, &keyvals, &count)) {
        for (int i = 0; i < count; i++) {
            if (keys[i].level == targetLevel && keyvals[i] != 0 && keyvals[i] <= 0x7f) {
                result = keyvals[i];
                break;
            }
        }
        g_free(keys);
        g_free(keyvals);
    }
    return result;
}

}  // namespace

std::vector<BareKeyBinding> bareKeyBindings() {
    std::vector<BareKeyBinding> bindings;
    for (const auto& entry: registry) {
        if (entry.kind == Kind::BARE) {
            bindings.push_back({entry.keyLabel, _(entry.description), _(entry.group), entry.action, entry.target});
        }
    }
    return bindings;
}

std::vector<SheetEntry> sheetEntries() {
    std::vector<SheetEntry> rows;
    for (const auto& entry: registry) {
        rows.push_back({entry.keyLabel, _(entry.description), _(entry.group), entry.action, entry.kind == Kind::BARE});
    }
    return rows;
}

bool isSheetAction(const std::string& action) {
    return std::any_of(std::begin(registry), std::end(registry),
                       [&](const Entry& e) { return e.kind == Kind::ACCEL && action == e.action; });
}

std::optional<std::string> bareKeyFor(const std::string& action, GVariant* target) {
    for (const auto& entry: registry) {
        if (entry.kind != Kind::BARE || !entry.hint || action != entry.action) {
            continue;
        }
        const bool sameTarget = entry.target == NO_TARGET ?
                                        target == nullptr :
                                        target && g_variant_is_of_type(target, G_VARIANT_TYPE_UINT64) &&
                                                g_variant_get_uint64(target) == static_cast<guint64>(entry.target);
        if (sameTarget) {
            return entry.keyLabel;
        }
    }
    return std::nullopt;
}

bool handleBareKey(Control* control, guint keyval, GdkModifierType state, bool fromChrome, guint keycode) {
    auto* window = control->getWindow();
    if (!window) {
        return false;
    }
    auto* canvas = window->getXournal()->getWidget();
    if ((!fromChrome && gtk_window_get_focus(GTK_WINDOW(window->getWindow())) != canvas) || control->getTextEditor()) {
        return false;
    }

    const auto modifiers = state & gtk_accelerator_get_default_mod_mask();
    if (modifiers != 0 && modifiers != GDK_SHIFT_MASK) {
        return false;
    }

    if (keyval > 0x7f && keycode != 0) {
        const int targetLevel = (modifiers & GDK_SHIFT_MASK) ? 1 : 0;
        keyval = latinKeyvalForKeycode(gtk_widget_get_display(canvas), keycode, targetLevel, keyval);
    }
    keyval = gdk_keyval_to_lower(keyval);
    for (const auto& entry: registry) {
        if (matches(entry, keyval)) {
            return (modifiers == 0 || entry.allowShift) && entry.run(control, canvas, entry, keyval);
        }
    }
    return false;
}

}  // namespace xoj::keys

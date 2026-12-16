#include "Plugin.h"

#include <algorithm>  // for max
#include <array>      // for array

#include <gdk/gdk.h>      // for GdkModifierType
#include <glib-object.h>  // for G_CALLBACK, g_signal_connect
#include <glib.h>         // for g_key_file_free, g_warning, g_free

#include "util/Assert.h"     // for xoj_assert
#include "util/PathUtil.h"   // for toGFilename
#include "util/XojMsgBox.h"  // for XojMsgBox

#include "config-features.h"  // for ENABLE_PLUGINS

#ifdef ENABLE_PLUGINS

#include <utility>  // for move, pair

#include "gui/toolbarMenubar/PluginPlaceholderLabel.h"  // for the PlaceholderLabel Plugin
#include "gui/toolbarMenubar/ToolMenuHandler.h"         // for ToolMenuHandler
#include "gui/inputdevices/InputEvents.h"                // for KeyEvent
#include "util/i18n.h"                                  // for _
#include "util/raii/GObjectSPtr.h"

#include "config.h"  // for PROJECT_VERSION

extern "C" {
#include <lauxlib.h>  // for luaL_Reg, luaL_newstate, luaL_requiref
#include <lua.h>      // for lua_getglobal, lua_getfield, lua_setf...
#include <lualib.h>   // for luaL_openlibs
}

#include "luapi_application.h"  // for luaopen_app
#include "PluginShortcut.h"      // for parseShortcut, matchesShortcut

/*
 ** these libs are loaded by lua.c and are readily available to any Lua
 ** program
 */
constexpr std::array loadedlibs{luaL_Reg{"app", luaopen_app}};

Plugin::Plugin(Control* control, std::string name, fs::path path):
        control(control), name(std::move(name)), path(std::move(path)) {
    loadIni();
}

Plugin::~Plugin() {
    for (auto& m: menuEntries) {
        if (m.action) {
            g_signal_handlers_disconnect_by_data(m.action.get(), &m);
        }
    }
}

auto Plugin::getPluginFromLua(lua_State* lua) -> Plugin* {
    if (!lua) {
        return nullptr;
    }
    lua_getfield(lua, LUA_REGISTRYINDEX, "Xournalpp_Plugin");

    if (lua_islightuserdata(lua, -1)) {
        auto* data = static_cast<Plugin*>(lua_touserdata(lua, -1));
        lua_pop(lua, 1);
        return data;
    }

    lua_pop(lua, 1);
    return nullptr;
}

void Plugin::registerToolbar() {
    if (!this->valid || !this->enabled || !this->lua) {
        return;
    }

    inInitUi = true;

    lua_getglobal(lua.get(), "initUi");
    if (lua_isfunction(lua.get(), -1) == 1) {
        lua_pop(lua.get(), 1);
        if (callFunction("initUi")) {
            g_message("Plugin \"%s\" UI initialized", name.c_str());
        } else {
            g_warning("Plugin \"%s\" init failed!", name.c_str());
        }
    } else {
        lua_pop(lua.get(), 1);
        g_message("Plugin \"%s\" has no UI init", name.c_str());
    }

    inInitUi = false;
}

size_t Plugin::populateMenuSection(GtkApplicationWindow* win, size_t startId) {
    if (menuEntries.empty() || !this->enabled) {
        // No entries - nothing to do
        return startId;
    }

    constexpr char PATH_SEP = '/';

    // The menu should never be populated twice.
    // If this assert ever fails, do not recreate the GSimpleAction's below
    xoj_assert(!menuSection);

    this->menuSection.reset(g_menu_new(), xoj::util::adopt);

    // Non-owning map from parent path to submenu GMenu
    std::map<std::string, GMenu*> submenuMap;
    GMenu* const rootMenu = menuSection.get();
    submenuMap[""] = rootMenu;

    auto normalizePath = [](const std::string& path) {
        std::string normalized;
        normalized.reserve(path.size());

        bool lastWasSep = true;
        for (char c: path) {
            if (c == PATH_SEP) {
                if (!lastWasSep) {
                    normalized += c;
                }
                lastWasSep = true;
            } else {
                normalized += c;
                lastWasSep = false;
            }
        }

        if (!normalized.empty() && normalized.back() == PATH_SEP) {
            normalized.pop_back();
        }

        return normalized;
    };

    // Helper to get or create parent menu for a given path
    auto getOrCreateParent = [&submenuMap, rootMenu](auto& self, const std::string& parentPath) -> GMenu* {
        if (parentPath.empty()) {
            return rootMenu;
        }

        auto it = submenuMap.find(parentPath);
        if (it != submenuMap.end()) {
            return it->second;
        }

        size_t sep = parentPath.rfind(PATH_SEP);
        std::string parentPrefix = sep == std::string::npos ? std::string() : parentPath.substr(0, sep);
        std::string segment = sep == std::string::npos ? parentPath : parentPath.substr(sep + 1);

        GMenu* parentMenu = self(self, parentPrefix);
        xoj::util::GObjectSPtr<GMenu> submenu(g_menu_new(), xoj::util::adopt);
        xoj::util::GObjectSPtr<GMenuItem> item(g_menu_item_new_submenu(segment.c_str(), G_MENU_MODEL(submenu.get())),
                                               xoj::util::adopt);
        g_menu_append_item(parentMenu, item.get());
        submenuMap[parentPath] = submenu.get();
        return submenu.get();
    };

    for (auto& m: menuEntries) {
        GMenu* parentMenu = getOrCreateParent(getOrCreateParent, normalizePath(m.parentPath));

        std::string actionName = G_ACTION_NAME_PREFIX;
        actionName += std::to_string(startId++);
        m.action.reset(g_simple_action_new(actionName.c_str(), nullptr), xoj::util::adopt);

        actionName = "win." + actionName;
        xoj::util::GObjectSPtr<GMenuItem> entry(g_menu_item_new(m.label.c_str(), actionName.c_str()), xoj::util::adopt);

        g_menu_append_item(parentMenu, entry.get());

        // This might fail, when the vector reallocates, but then the order of initialisation is violated
        g_signal_connect(
                m.action.get(), "activate",
                G_CALLBACK(+[](GSimpleAction*, GVariant*, MenuEntry* me) { me->plugin->executeMenuEntry(me); }), &m);

        g_action_map_add_action(G_ACTION_MAP(win), G_ACTION(m.action.get()));

        if (!m.accelerator.empty()) {
            const char* accels[2] = {m.accelerator.c_str(), nullptr};
            gtk_application_set_accels_for_action(gtk_window_get_application(GTK_WINDOW(win)), actionName.c_str(),
                                                  accels);
        }
    }
    return startId;
}

void Plugin::executeMenuEntry(MenuEntry* entry) { callFunction(entry->callback, entry->mode); }

bool Plugin::handleKeyPress(const KeyEvent& event) {
    if (!this->enabled) {
        return false;
    }

    for (auto& entry: menuEntries) {
        if (entry.shortcutKeyval == 0 ||
            !xoj::plugin::matchesShortcut({entry.shortcutKeyval, entry.shortcutModifiers}, event.keyval,
                                           event.state)) {
            continue;
        }

        // Consume a matched shortcut even if the Lua callback reports an error. Otherwise the key could fall through
        // to an unrelated built-in action after the plugin has already shown its error dialog.
        callFunction(entry.callback, entry.mode);
        return true;
    }

    return false;
}

auto Plugin::registerMenu(std::string label, std::string callback, ptrdiff_t mode, std::string accelerator,
                          std::string parentPath, std::string shortcut) -> size_t {
    menuEntries.emplace_back(this, std::move(label), std::move(callback), mode, std::move(accelerator),
                             std::move(parentPath), std::move(shortcut));

    auto& entry = menuEntries.back();
    if (auto parsed = xoj::plugin::parseShortcut(entry.shortcut)) {
        entry.shortcutKeyval = parsed->keyval;
        entry.shortcutModifiers = parsed->modifiers;
    }

    return menuEntries.size() - 1;
}

void Plugin::registerToolButton(ToolMenuHandler* toolMenuHandler) {
    if (toolbarButtonEntries.empty() || !this->enabled) {
        // No entries - nothing to do
        return;
    }

    for (auto&& t: toolbarButtonEntries) {
        g_message("Add toolbar button with id: %s and icon: %s", t.toolbarId.c_str(), t.iconName.c_str());
        toolMenuHandler->addPluginItem(&t);
    }
}

void Plugin::executeToolbarButton(ToolbarButtonEntry* entry) { callFunction(entry->callback, entry->mode); }

void Plugin::registerToolButton(std::string description, std::string toolbarId, std::string iconName,
                                std::string callback, ptrdiff_t mode) {
    if (toolbarId == "") {
        return;
    }
    toolbarId = "Plugin::" + toolbarId;  // In order to avoid name collisions with built in toolbar id's.
    toolbarButtonEntries.emplace_back(this, std::move(description), std::move(toolbarId), std::move(iconName),
                                      std::move(callback), mode);
}

auto Plugin::getControl() const -> Control* { return control; }

void Plugin::loadIni() {
    GKeyFile* config = g_key_file_new();
    g_key_file_set_list_separator(config, ',');

    auto filename = path / "plugin.ini";
    if (!g_key_file_load_from_file(config, Util::toGFilename(filename).c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(config);
        return;
    }

    auto LOAD_FROM_INI = [config](auto& target, char const* group, char const* key) {
        char* value = g_key_file_get_string(config, group, key, nullptr);
        if (value != nullptr) {
            target = value;
            g_free(value);
        }
    };

    LOAD_FROM_INI(author, "about", "author");
    LOAD_FROM_INI(version, "about", "version");
    LOAD_FROM_INI(description, "about", "description");

    if (version == "<xournalpp>") {
        version = PROJECT_VERSION;
    }

    LOAD_FROM_INI(mainfile, "plugin", "mainfile");

    std::string defaultEnabledStr;
    LOAD_FROM_INI(defaultEnabledStr, "default", "enabled");

    defaultEnabled = defaultEnabledStr == "true";
    enabled = defaultEnabled;

    g_key_file_free(config);

    this->valid = true;
}

void Plugin::registerXournalppLibs(lua_State* luaPtr) {
    for (auto const& lib: loadedlibs) {
        luaL_requiref(luaPtr, lib.name, lib.func, 1);
        // remove lib
        lua_pop(luaPtr, 1);
    }
}

void Plugin::addPluginToLuaPath() {
    lua_getglobal(lua.get(), "package");

    // get field "path" from table at top of stack (-1)
    lua_getfield(lua.get(), -1, "path");

    // grab path string from top of stack
    std::string luaPath = lua_tostring(lua.get(), -1);

    // prepend the path of the current plugin
    auto curPath = this->path / "?.lua";
    std::string combinedPath = curPath.string() + ";" + luaPath;

    // get rid of the std::string on the stack we just pushed
    lua_pop(lua.get(), 1);

    // push the new one
    lua_pushstring(lua.get(), combinedPath.c_str());

    // set the field "path" in table at -2 with value at top of stack
    lua_setfield(lua.get(), -2, "path");

    // get rid of package table from top of stack
    lua_pop(lua.get(), 1);
}

void Plugin::loadScript() {
    if (mainfile.empty()) {
        this->valid = false;
        return;
    }

    if (mainfile.find("..") != std::string::npos) {
        g_warning("Plugin \"%s\" contains unsupported path \"%s\"", name.c_str(), mainfile.c_str());
        this->valid = false;
        return;
    }

    if (!this->enabled) {
        return;
    }


    // Create Lua state variable
    lua.reset(luaL_newstate());

    // Load Lua libraries
    luaL_openlibs(lua.get());

    // Load but don't run the Lua script
    auto luafile = path / mainfile;
    int status = luaL_loadfile(lua.get(), luafile.string().c_str());
    if (status != LUA_OK) {
        const char* errMsg = lua_tostring(lua.get(), -1);
        XojMsgBox::showPluginMessage(name, errMsg, true);

        // Error out if file can't be read
        g_warning("Could not load plugin Lua file. Error: \"%s\", error code: %d (syntax error: %s)", errMsg, status, status == LUA_ERRSYNTAX ? "true" : "false");
        this->valid = false;
        return;
    }

    // Register Plugin object to Lua instance
    lua_pushlightuserdata(lua.get(), this);
    lua_setfield(lua.get(), LUA_REGISTRYINDEX, "Xournalpp_Plugin");

    registerXournalppLibs(lua.get());

    addPluginToLuaPath();

    // Run the loaded Lua script
    if (lua_pcall(lua.get(), 0, 0, 0) != LUA_OK) {
        const char* errMsg = lua_tostring(lua.get(), -1);
        XojMsgBox::showPluginMessage(name, errMsg, true);

        g_warning("Could not run plugin Lua file: \"%s\", error: \"%s\"", char_cast(luafile.u8string().c_str()),
                  errMsg);
        this->valid = false;
        return;
    }
}

auto Plugin::callFunction(const std::string& fnc, ptrdiff_t mode) -> bool {
    if (!this->lua || !this->valid) {
        return false;
    }
    lua_getglobal(lua.get(), fnc.c_str());

    int numArgs = 0;

    if (mode != std::numeric_limits<ptrdiff_t>::max()) {
        lua_pushinteger(lua.get(), mode);
        numArgs = 1;
    }

    // Run the function
    if (lua_pcall(lua.get(), numArgs, 0, 0)) {
        const char* errMsg = lua_tostring(lua.get(), -1);
        XojMsgBox::showPluginMessage(name, errMsg, true);

        g_warning("Error in Plugin: \"%s\", error: \"%s\"", name.c_str(), errMsg);
        lua_pop(lua.get(), 1);
        return false;
    }

    return true;
}

auto Plugin::callFunction(const std::string& fnc, const char* s) -> bool {
    if (!this->lua || !this->valid) {
        return false;
    }
    lua_getglobal(lua.get(), fnc.c_str());

    lua_pushstring(lua.get(), s);

    // Run the function
    if (lua_pcall(lua.get(), 1, 0, 0)) {
        const char* errMsg = lua_tostring(lua.get(), -1);
        XojMsgBox::showPluginMessage(name, errMsg, true);

        g_warning("Error in Plugin: \"%s\", error: \"%s\"", name.c_str(), errMsg);
        lua_pop(lua.get(), 1);
        return false;
    }

    return true;
}

auto Plugin::getName() const -> std::string const& { return name; }
auto Plugin::getDescription() const -> std::string const& { return description; }
auto Plugin::getAuthor() const -> std::string const& { return author; }
auto Plugin::getVersion() const -> std::string const& { return version; }
auto Plugin::getPath() const -> fs::path const& { return path; }

auto Plugin::isEnabled() const -> bool { return enabled; }
void Plugin::setEnabled(bool lEnabled) { this->enabled = lEnabled; }
auto Plugin::isDefaultEnabled() const -> bool { return defaultEnabled; }

auto Plugin::isInInitUi() const -> bool { return inInitUi; }
auto Plugin::isValid() const -> bool { return valid; }

void Plugin::registerPlaceholders(ToolMenuHandler* toolMenuHandler) {
    if (toolbarPlaceholderEntries.empty() || !this->enabled) {
        // No entries - nothing to do
        return;
    }
    for (auto& pair: toolbarPlaceholderEntries) {
        g_message("Plugin: Adding placeholder to ToolMenuHandler: %s", pair.first.c_str());
        toolMenuHandler->addPluginPlaceholderItem(pair.second.get());
    }
}

void Plugin::registerPlaceholder(const std::string& toolbarId, const std::string& description) {
    std::string prefixedId = "Plugin::" + toolbarId;
    if (toolbarPlaceholderEntries.find(prefixedId) == toolbarPlaceholderEntries.end()) {
        auto entry = std::make_unique<ToolbarPlaceholderEntry>();
        entry->toolbarId = prefixedId;
        entry->description = description;
        entry->value = "";
        entry->label = nullptr;  // Will be set when toolbar is built
        toolbarPlaceholderEntries[prefixedId] = std::move(entry);
    }
}

void Plugin::setPlaceholderValue(const std::string& toolbarId, const std::string& value) {
    std::string prefixedId = toolbarId.rfind("Plugin::", 0) == 0 ? toolbarId : "Plugin::" + toolbarId;
    auto it = toolbarPlaceholderEntries.find(prefixedId);
    if (it != toolbarPlaceholderEntries.end()) {
        it->second->value = value;
        if (it->second->label) {
            it->second->label->setText(value.empty() ? getDisplayId(it->second->toolbarId) : value);
        }
    } else {
        g_warning("setPlaceholderValue: placeholder id '%s' does not exist", prefixedId.c_str());
    }
}

#endif

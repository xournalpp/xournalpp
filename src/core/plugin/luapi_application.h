/*
 * Xournal++
 *
 * Lua API, application library
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */
#pragma once

#include <cstring>
#include <exception>  // for exception
#include <limits>     // for numeric_limits
#include <memory>
#include <shared_mutex>
#include <sstream>
#include <unordered_set>
#include <variant>

#include <gtk/gtk.h>
#include <pango/pango.h>
#include <pango/pangocairo.h>
#include <stdint.h>

#include "control/Control.h"
#include "control/ExportHelper.h"
#include "control/LatexController.h"
#include "control/PageBackgroundChangeController.h"
#include "control/ScrollHandler.h"
#include "control/Tool.h"
#include "control/ToolEnums.h"               // for ToolSize, ToolType
#include "control/actions/ActionDatabase.h"  // for ActionDatabase
#include "control/actions/ActionProperties.h"
#include "control/jobs/ExportParameters.h"
#include "control/layer/LayerController.h"
#include "control/pagetype/PageTypeHandler.h"
#include "control/settings/Settings.h"
#include "control/tools/EditSelection.h"
#include "control/tools/ImageHandler.h"
#include "control/zoom/ZoomControl.h"
#include "enums/Action.enum.h"
#include "gui/Layout.h"
#include "gui/MainWindow.h"
#include "gui/PageView.h"
#include "gui/XournalView.h"
#include "gui/dialog/FileChooserFiltersHelper.h"
#include "gui/dialog/XojOpenDlg.h"  // for XojO...
#include "gui/dialog/XojSaveDlg.h"  // for XojS...
#include "gui/sidebar/Sidebar.h"
#include "gui/toolbarMenubar/model/ColorPalette.h"  // for Palette
#include "gui/widgets/XournalWidget.h"
#include "model/Document.h"
#include "model/Element.h"
#include "model/Font.h"
#include "model/Image.h"
#include "model/Link.h"
#include "model/SplineSegment.h"
#include "model/Stroke.h"
#include "model/StrokeStyle.h"
#include "model/TexImage.h"
#include "model/Text.h"
#include "model/XojPage.h"  // IWYU pragma: keep for XojPage
#include "plugin/LayerElementsWithSelection.h"
#include "plugin/Plugin.h"
#include "undo/InsertUndoAction.h"
#include "util/GVariantTemplate.h"    // for makeGVariant
#include "util/PathUtil.h"            // for clea...
#include "util/PopupWindowWrapper.h"  // for PopupWindowWrapper
#include "util/StringUtils.h"
#include "util/XojMsgBox.h"
#include "util/i18n.h"              // for _
#include "util/raii/GObjectSPtr.h"  // for GObjectSPtr (font validation)
#include "util/safe_casts.h"        // for round_cast, as_signed, as_unsigned

#include "ActionBackwardCompatibilityLayer.h"

extern "C" {
#include <lauxlib.h>  // for luaL_Reg, luaL_newstate, luaL_requiref
#include <lua.h>      // for lua_getglobal, lua_getfield, lua_setf...
#include <lualib.h>   // for luaL_openlibs

#include "undo/PageSizeChangeUndoAction.h"
}

/*
 * Helper function used in the rest of this code to obtain elements from the document:
 * - "type" is a string ("layer", "page", "selection" or "all") specifying if we want to retrieve, respectively,
 * elements from the current layer, page, selection, or from all the document.
 * - "elType" is the kind of elements we want to extract (ELEMENT_TEXT, ELEMENT_IMAGE, ELEMENT_STROKE...)
 * It returns a tuple containing:
 * - an (optional) string to check if an error occurred
 * - a list of tuples containing for each element the element itself, and optionally (when type == all) its page and
 * optionally (when type == all or type == page) its layer number, indexed from 1 for interoperability with the lua API.
 *
 * The caller must hold a shared lock on the document while using the returned elements.
 */
static std::tuple<std::optional<std::string>,       // Error
                  std::vector<std::tuple<           // For each element
                          const Element*,           // return the element
                          std::optional<size_t>,    // its page when type == all
                          std::optional<size_t>>>>  // its layer when type == all
        getElementsFromHelper(Control* control, const std::string& type, ElementType elType) {
    std::vector<std::tuple<const Element*, std::optional<size_t>, std::optional<size_t>>> elements = {};

    const auto collectLayerElements = [&](const Layer* layer, const InsertionOrder* selectionInsertionOrder,
                                          std::optional<size_t> pageNumber, std::optional<size_t> layerNumber) {
        const auto collectElements = [&](const auto& view) {
            for (const Element* e: view) {
                if (e->getType() == elType) {
                    elements.push_back(std::make_tuple(e, pageNumber, layerNumber));
                }
            }
        };
        if (selectionInsertionOrder != nullptr) {
            collectElements(xoj::plugin::layerElementsWithSelection(layer, *selectionInsertionOrder));
        } else {
            collectElements(layer->getElementsView());
        }
    };

    const auto selectionInsertionOrderForLayer = [](const EditSelection* selection, const PageRef& page,
                                                    const Layer* layer) -> const InsertionOrder* {
        if (selection != nullptr && selection->getView() != nullptr && selection->getView()->getPage() == page &&
            page->getSelectedLayer() == layer) {
            return &selection->getInsertionOrder();
        }
        return nullptr;
    };

    if (type == "all") {
        auto* selection = control->getWindow()->getXournal()->getSelection();
        auto* doc = control->getDocument();
        for (size_t i = 0; i < doc->getPageCount(); i++) {
            PageRef p = doc->getPage(i);
            size_t layerID = 1;  // Layer 0 is for background and is not listed here
            for (const Layer* l: p->getLayersView()) {
                // Non-background layers and pages start at index 1
                collectLayerElements(l, selectionInsertionOrderForLayer(selection, p, l), std::make_optional(i + 1),
                                     std::make_optional(layerID));
                layerID++;
            }
        }
    } else if (type == "page") {
        auto* selection = control->getWindow()->getXournal()->getSelection();
        PageRef p = control->getCurrentPage();
        size_t layerID = 1;  // Layer 0 is for background and is not listed here
        for (const Layer* l: p->getLayersView()) {
            // We index pages from 1 since this is what the Lua API assumes,
            // and non-background layers also start at index 1
            collectLayerElements(l, selectionInsertionOrderForLayer(selection, p, l), std::nullopt,
                                 std::make_optional(layerID));
            layerID++;
        }
    } else if (type == "layer") {
        auto* selection = control->getWindow()->getXournal()->getSelection();
        PageRef p = control->getCurrentPage();
        Layer* layer = p->getSelectedLayer();
        collectLayerElements(layer, selectionInsertionOrderForLayer(selection, p, layer), std::nullopt, std::nullopt);
    } else if (type == "selection") {
        auto sel = control->getWindow()->getXournal()->getSelection();
        if (sel) {
            auto v = sel->getElementsView();
            for (auto e = v.begin(); e != v.end(); ++e) {
                if ((*e)->getType() == elType) {
                    elements.push_back(std::make_tuple(*e, std::nullopt, std::nullopt));
                }
            }
        } else {
            return std::make_tuple(std::make_optional("There is no selection"), elements);
        }
    } else {
        std::stringstream err_msg;
        err_msg << "Unknown argument (" << type << ") for getting selection";
        return std::make_tuple(std::make_optional(err_msg.str()), elements);
    }
    return std::make_tuple(std::nullopt, elements);
}

static int luaLErrorAfterUnlock(lua_State* L, std::shared_lock<Document>& lock, const std::string& message) {
    // Lua errors may use longjmp and bypass destructors unless Lua is compiled as C++:
    // https://www.lua.org/manual/5.4/manual.html#4.4
    // https://www.lua.org/pil/24.3.2.html
    // http://lua-users.org/wiki/ErrorHandlingBetweenLuaAndCplusplus
    lock.unlock();
    return luaL_error(L, "%s", message.c_str());
}


/*
 * Code conventions:
 *     Error handling:
 *         luapi functions should call `return luaL_error(L, fmt, ...)` if
 *         something *unexpected happens* (e.g. wrong arguments). This throws a
 *         real lua error.
 *         They may also `return nil, errorMessage`. This behavior is reserved for
 *         things that are *expected to happen* (e.g. ressource is not
 *         available).
 */

/**
 * Renames file 'from' to file 'to' in the file system.
 * Overwrites 'to' if it already exists.
 *
 * @param from string
 * @param to string
 * @return number|nil Returns 1 on success, and (nil, message) on failure.
 * @return string
 *
 * Example:
 *   assert(app.glib_rename("path/to/foo", "other/bar"))
 *
 * Preferred to os.rename() because it works across
 * partitions. Uses glib's rename function.
 *
 * Returns 1 on success, and (nil, message) on failure.
 */
static int applib_glib_rename(lua_State* L) {
    GError* err = nullptr;
    xoj::util::GObjectSPtr<GFile> to(g_file_new_for_path(lua_tostring(L, -1)), xoj::util::adopt);
    xoj::util::GObjectSPtr<GFile> from(g_file_new_for_path(lua_tostring(L, -2)), xoj::util::adopt);

    g_file_move(from.get(), to.get(), G_FILE_COPY_OVERWRITE, nullptr, nullptr, nullptr, &err);
    if (err) {
        // return nil, error message
        lua_pushnil(L);
        lua_pushfstring(L, "%s (error code: %d)", err->message, err->code);
        g_error_free(err);
        return 2;
    } else {
        // return 1
        lua_pushinteger(L, 1);
        return 1;
    }
}


/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_fileDialogSave() instead.
 *
 * @deprecated
 * Create a 'Save As' native dialog and return as a string
 * the filepath of the location the user chose to save.
 *
 * @param filename string suggestion for a filename, defaults to "Untitled"
 * @return string path of the selected location
 *
 * Examples:
 *   local filename = app.saveAs() -- defaults to suggestion "Untitled"
 *   local filename = app.saveAs("foo") -- suggests "foo" as filename
 */
static int applib_saveAs(lua_State* L) {
    gint res;
    int args_returned = 0;  // change to 1 if user chooses file

    const char* filename = luaL_checkstring(L, -1);

    // Create a 'Save As' native dialog
    xoj::util::GObjectSPtr<GtkFileChooserNative> native(
            gtk_file_chooser_native_new(_("Save file"), nullptr, GTK_FILE_CHOOSER_ACTION_SAVE, nullptr, nullptr),
            xoj::util::adopt);

    // If user tries to overwrite a file, ask if it's OK
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(native.get()), TRUE);
    // Offer a suggestion for the filename if filename absent
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(native.get()),
                                      filename ? filename : (std::string{_("Untitled")}).c_str());

    // Wait until user responds to dialog
    res = gtk_native_dialog_run(GTK_NATIVE_DIALOG(native.get()));

    // Return the filename chosen to lua
    if (res == GTK_RESPONSE_ACCEPT) {
        char* filename = static_cast<char*>(gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(native.get())));

        lua_pushlstring(L, filename, strlen(filename));
        g_free(static_cast<gchar*>(filename));
        args_returned = 1;
    }

    return args_returned;
}

/**
 * Create a 'Save As' dialog and once the user has chosen the filepath of the location to save
 * calls the specified callback function to which it passes the filepath or the empty string, if the
 * operation was cancelled.
 *
 * @param cb string name of the callback function(path:string) to call when a file has been chosen
 * @param filename string suggestion for a filename, defaults to "Untitled"
 *
 * Examples:
 *   app.fileDialogSave("cb") -- defaults to suggestion "Untitled" in current working directory
 *   app.fileDialogSave("cb", "foo") -- suggests "foo" as filename in current working directory
 *   app.fileDialogSave("cb", "/path/to/folder/bar.png") -- suggestes the given absolute path
 */
static int applib_fileDialogSave(lua_State* L) {

    lua_settop(L, 2);  // discard extra arguments
    const char* luaCallback = luaL_checkstring(L, 1);
    fs::path suggestedPath{luaL_optstring(L, 2, _("Untitled"))};

    if (!suggestedPath.has_parent_path()) {
        suggestedPath = "." / suggestedPath;
    }

    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();

    auto callback = [plugin, luaCallback = std::string(luaCallback)](std::optional<fs::path> p) {
        if (p && !p->empty()) {
            plugin->callFunction(luaCallback, p.value().string().c_str());
        } else {
            plugin->callFunction(luaCallback, "");
        }
    };

    auto popup = xoj::popup::PopupWindowWrapper<xoj::SaveExportDialog>(ctrl->getSettings(), std::move(suggestedPath),
                                                                       _("Save File"), _("Save"), std::move(callback));
    popup.showNative(GTK_WINDOW(ctrl->getWindow()->getWindow()));

    return 0;
}


/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_fileDialogOpen() instead.
 *
 * @deprecated
 * Create a 'Open File' native dialog and return as a string
 * the filepath the user chose to open.
 *
 * @param types string[] array of the different allowed extensions e.g. {'\*.bmp', '\*.png'}
 * @returns string path of the selected location
 *
 * Examples:
 *   path = app.getFilePath({})
 *   path = app.getFilePath({'*.bmp', '*.png'})
 */
static int applib_getFilePath(lua_State* L) {
    xoj::util::GObjectSPtr<GtkFileChooserNative> native(
            gtk_file_chooser_native_new(_("Open file"), nullptr, GTK_FILE_CHOOSER_ACTION_OPEN, nullptr, nullptr),
            xoj::util::adopt);
    gint res;
    int args_returned = 0;  // change to 1 if user chooses file
    char* filename;

    // Get vector of supported formats from Lua stack
    std::vector<std::string> formats;
    // stack now contains: -1 => table
    lua_pushnil(L);
    // stack now contains: -1 => nil; -2 => table
    while (lua_next(L, -2)) {
        // stack now contains: -1 => value; -2 => key; -3 => table
        const char* value = lua_tostring(L, -1);
        formats.push_back(value);
        lua_pop(L, 1);
        // stack now contains: -1 => key; -2 => table
    }
    // stack now contains: -1 => table
    lua_pop(L, 1);  // Stack is now the same as it was on entry to this function
    if (formats.size() > 0) {
        GtkFileFilter* filterSupported = gtk_file_filter_new();
        gtk_file_filter_set_name(filterSupported, _("Supported files"));
        for (std::string format: formats) {
            gtk_file_filter_add_pattern(filterSupported, format.c_str());
        }
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(native.get()), filterSupported);
    }

    // Wait until user responds to dialog
    res = gtk_native_dialog_run(GTK_NATIVE_DIALOG(native.get()));
    // Return the filename chosen to lua
    if (res == GTK_RESPONSE_ACCEPT) {
        filename = static_cast<char*>(gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(native.get())));
        lua_pushlstring(L, filename, strlen(filename));
        g_free(static_cast<gchar*>(filename));
        args_returned = 1;
    }
    // Destroy the dialog and free memory
    return args_returned;
}

/**
 * Create an 'Open File' dialog and when the user has chosen a filepath
 * call a callback function whose sole argument is the filepath.
 *
 * @param cb string name of the callback function(path:string) to call when a file was chosen
 * @param types string[] array of the different allowed extensions e.g. {'\*.bmp', '\*.png'}
 *
 * Examples:
 *   app.fileDialogOpen("cb", {})
 *   app.fileDialogOpen("cb", {'*.bmp', '*.png'})
 */
static int applib_fileDialogOpen(lua_State* L) {

    // discard any extra arguments passed in
    lua_settop(L, 2);
    const char* callback = luaL_checkstring(L, 1);

    // Get vector of supported formats from Lua stack
    std::vector<std::string> formats;
    // stack now contains: -1 => table
    lua_pushnil(L);
    // stack now contains: -1 => nil; 2 => table, 1 => string
    while (lua_next(L, 2)) {
        // stack now contains: -1 => value; -2 => key; 2 => table, 1 => string
        const char* value = lua_tostring(L, -1);
        formats.push_back(value);
        lua_pop(L, 1);
        // stack now contains: -1 => key; 2 => table, 1 => string
    }
    lua_pop(L, 1);  // Stack is now the same as it was on entry to this function

    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();

    xoj::OpenDlg::showMultiFormatDialog(ctrl->getGtkWindow(), formats,
                                        [plugin, callback = std::string(callback)](fs::path path) {
                                            g_message("%s", (_F("file: {1}") % path.string()).c_str());
                                            plugin->callFunction(callback, path.string().c_str());
                                        });
    return 0;
}


/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_openDialog() instead.
 *
 * @deprecated
 * Example: local result = app.msgbox("Test123", {[1] = "Yes", [2] = "No"})
 * Pops up a message box with two buttons "Yes" and "No" and returns 1 for yes, 2 for no
 */
static int applib_msgbox(lua_State* L) {
    const char* msg = luaL_checkstring(L, 1);

    // discard any extra arguments passed in
    lua_settop(L, 2);
    luaL_checktype(L, 2, LUA_TTABLE);

    lua_pushnil(L);  // initial key for table traversal with `next`

    std::vector<XojMsgBox::Button> buttons;

    while (lua_next(L, 2) != 0) {
        int index = static_cast<int>(lua_tointeger(L, -2));
        const char* buttonText = luaL_checkstring(L, -1);
        lua_pop(L, 1);

        buttons.emplace_back(buttonText, index);
    }

    Plugin* plugin = Plugin::getPluginFromLua(L);

    int result = XojMsgBox::askPluginQuestion(plugin->getName(), msg, buttons);
    lua_pushinteger(L, result);
    return 1;
}

/**
 * Open a dialog with arbitrary text and buttons (with callbacks)
 *
 * @param message string
 * @param options table<integer, string> integer to button texts
 * @param cb string name of the callback function(button:integer) to call on user interaction
 * @param error boolean is this message an error (optional)
 *
 * Example 1: app.openDialog("Test123", {[1] = "Yes", [2] = "No"}, "cb", false)
 *   or       app.openDialog("Test123", {"Yes", "No"}, "cb")
 * Pops up a message box with two buttons "Yes" and "No" and executed function "cb" whose single parameter is the number
 * corresponding to the button the user clicked.
 *
 * If the optional boolean parameter is true, the dialog is treated as an error message
 * Example 2: app.openDialog("Invalid parameter", {"Ok"}, "", true)
 *
 * Warning: the callback function is never called if the dialog is closed without pressing one of the custom buttons.
 */
static int applib_openDialog(lua_State* L) {
    const char* msg = luaL_checkstring(L, 1);

    // discard any extra arguments passed in
    lua_settop(L, 4);
    luaL_checktype(L, 2, LUA_TTABLE);

    lua_pushnil(L);  // initial key for table traversal with `next`

    std::vector<XojMsgBox::Button> buttons;

    while (lua_next(L, 2) != 0) {
        int index = static_cast<int>(lua_tointeger(L, -2));
        const char* buttonText = luaL_checkstring(L, -1);
        lua_pop(L, 1);

        buttons.emplace_back(buttonText, index);
    }

    std::string cb = luaL_optstring(L, 3, "");
    bool error = lua_toboolean(L, 4);

    Plugin* plugin = Plugin::getPluginFromLua(L);

    const std::string& pluginName = plugin->getName();
    auto header = (error ? std::string("<b>Error in </b>") : "") + std::string("Xournal++ Plugin «") + pluginName + "»";

    XojMsgBox::askQuestionWithMarkup(nullptr, header, msg, buttons, [cb, plugin](int response) {
        if (cb != "" && response >= 1) {
            plugin->callFunction(cb, static_cast<ptrdiff_t>(response));
        }
    });

    return 0;
}


/**
 * Allow to register menupoints and toolbar buttons. This needs to be called from initUi
 *
 * @param opts {menu: string, callback: string, toolbarID: string, mode:integer, accelerator:string, parentPath:string}
 *   options (`mode`, `toolbarID`, `accelerator` and `parentPath` are optional)
 * @return {menuId:integer}
 *
 * Example 1: app.registerUi({["menu"] = "HelloWorld", callback="printMessage", mode=1, accelerator="<Control>a"})
 * registers a menupoint with name "HelloWorld" executing a function named "printMessage", in mode 1,
 * which can be triggered via the "<Control>a" keyboard accelerator
 *
 * Example 2: app.registerUi({callback ="blueDashedPen", toolbarId="CUSTOM_PEN_1", iconName="bluePenIcon"})
 * registers a toolbar icon named "bluePenIcon" executing a function named "blueDashedPen", which can be added
 * to a toolbar via toolbar customization or by editing the toolbar.ini file using the name "Plugin::CUSTOM_PEN_1"
 * Note that in toolbar.ini the string "Plugin::" must always be prepended to the toolbarId specified in the plugin
 *
 * Example 3: app.registerUi({menu="Document", callback="newDoc", parentPath="File/New"})
 * registers a menu item "Document" under a submenu "File/New" in the Plugins menu.
 * Use "/" to create nested submenus, e.g., parentPath="File/Export/PDF" creates File > Export > PDF hierarchy.
 *
 * The mode and accelerator are optional. When specifying the mode, the callback function should have one parameter
   that receives the mode. This is useful for callback functions that are shared among multiple menu entries.
 *
 * The parentPath parameter creates submenu hierarchy. Without it, the menu item appears directly in the Plugins menu.
 * With parentPath, the item is placed under a nested submenu path. For example, parentPath="Tools/Custom"
 * creates "Plugins > [plugin name] > Tools > Custom > [menu item]".
 */
static int applib_registerUi(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    if (!plugin->isInInitUi()) {
        return luaL_error(L, "registerUi needs to be called within initUi()");
    }

    // discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    // Now to get the data out of the table
    // 'unpack' the table by putting the values onto
    // the stack first. Then convert those stack values
    // into an appropriate C type.
    lua_getfield(L, 1, "accelerator");
    lua_getfield(L, 1, "parentPath");
    lua_getfield(L, 1, "menu");
    lua_getfield(L, 1, "callback");
    lua_getfield(L, 1, "mode");
    lua_getfield(L, 1, "toolbarId");
    lua_getfield(L, 1, "iconName");
    // In Example 1 stack now has following:
    //    1 = {"menu"="MenuName", callback="functionName", mode=1, accelerator="<Control>a"}
    //   -7 = "<Control>a"
    //   -6 = "" (parentPath)
    //   -5 = "MenuName"
    //   -4 = "functionName"
    //   -3 = mode
    //   -2 = nil
    //   -1 = nil

    const char* accelerator = luaL_optstring(L, -7, "");
    const char* parentPath = luaL_optstring(L, -6, "");
    const char* menu = luaL_optstring(L, -5, "");
    const char* callback = luaL_optstring(L, -4, nullptr);
    const ptrdiff_t mode = luaL_optinteger(L, -3, std::numeric_limits<ptrdiff_t>::max());
    const char* toolbarId = luaL_optstring(L, -2, "");
    const char* iconName = luaL_optstring(L, -1, "");
    if (callback == nullptr) {
        return luaL_error(L, "Missing callback function!");
    }

    size_t menuId = plugin->registerMenu(menu, callback, mode, accelerator, parentPath);
    plugin->registerToolButton(menu, toolbarId, iconName, callback, mode);

    // Make sure to remove all vars which are put to the stack before!
    lua_pop(L, 7);

    // Add return value to the Stack
    lua_createtable(L, 0, 2);

    lua_pushstring(L, "menuId");
    lua_pushinteger(L, as_signed(menuId));
    lua_settable(L, -3); /* 3rd element from the stack top */

    return 1;
}

/**
 * Helper function to convert Lua stack items to GVariant*
 * Returns a floating reference to a new GVariant instance.
 */
GVariant* lua_to_gvariant(lua_State* L, int idx, const GVariantType* typeHint) {
    if (!typeHint) {
        return nullptr;
    }
    std::string typeString =
            std::string(g_variant_type_peek_string(typeHint), g_variant_type_get_string_length(typeHint));
    if (typeString.length() > 1) {
        g_warning("Unsupported type: %s", typeString.c_str());
        return nullptr;
    }
    const char* luaTypeName = lua_typename(L, lua_type(L, idx));

    switch (typeString[0]) {
        case 'b':  // Expecting boolean
            return g_variant_new_boolean(lua_toboolean(L, idx));
        case 'i':  // Expecting int32
            if (!lua_isinteger(L, idx)) {
                luaL_error(L, "Expected: int32, provided: %s", luaTypeName);
            }
            return g_variant_new_int32(lua_tointeger(L, idx));
        case 't':  // Expecting uint64
            if (!lua_isinteger(L, idx)) {
                luaL_error(L, "Expected: uint64, provided: %s", luaTypeName);
            }
            return g_variant_new_uint64(as_unsigned(lua_tointeger(L, idx)));
        case 'u':  // Expecting uint32 (Color)
            if (!lua_isinteger(L, idx)) {
                luaL_error(L, "Expected: uint32, provided: %s", luaTypeName);
            }
            return g_variant_new_uint32(as_unsigned(lua_tointeger(L, idx)));
        case 'd':  // Expecting double
            if (!lua_isnumber(L, idx)) {
                luaL_error(L, "Expected double, provided: %s", luaTypeName);
            }
            return g_variant_new_double(lua_tonumber(L, idx));
        case 's':  // Expecting string
            if (!lua_isstring(L, idx)) {
                luaL_error(L, "Expected string, provided: %s", luaTypeName);
            }
            return g_variant_new_string(lua_tostring(L, idx));
        default:
            g_warning("Unhandled type: %s", typeString.c_str());
            return nullptr;
    }
}

void lua_push_gvariant(lua_State* L, GVariant* state, const GVariantType* typeHint) {
    std::string typeString =
            std::string(g_variant_type_peek_string(typeHint), g_variant_type_get_string_length(typeHint));
    if (typeString.length() > 1) {
        g_warning("Unsupported type: %s", typeString.c_str());
        lua_pushnil(L);
        return;
    }

    switch (typeString[0]) {
        case 'b':  // Expecting boolean
            lua_pushboolean(L, getGVariantValue<bool>(state));
            break;
        case 'i':  // Expecting int32
            lua_pushinteger(L, getGVariantValue<int32_t>(state));
            break;
        case 't':  // Expecting uint64
            lua_pushinteger(L, getGVariantValue<uint64_t>(state));
            break;
        case 'u':  // Expecting uint32
            lua_pushinteger(L, getGVariantValue<uint32_t>(state));
            break;
        case 'd':  // Expecting double
            lua_pushnumber(L, getGVariantValue<double>(state));
            break;
        case 's':  // Expecting string
            lua_pushstring(L, getGVariantValue<const char*>(state));
            break;
        default:
            g_warning("Unhandled type: %s", typeString.c_str());
            lua_pushnil(L);
    }
}

/***
 * Change the action's state, triggering callbacks. Actions with state from an enum
 * (like ToolType, ToolSize, EraserSize, OrderChange) should be accessed via the app.C
 * table of constants for consistency between different versions of Xournal++
 * @param action Action
 * @param state any
 *
 * Example 1: app.changeActionState("select-tool",  app.C.Tool_text)
 * Example 2: app.changeActionState("set-layout-vertical", false)
 * Example 3: app.changeActionState("set-columns-or-rows", -3)      # 3 rows
 * Example 4: app.changeActionState("tool-color", 0xff0000)         # red color
 * Example 5: app.changeActionState("zoom", 2.25)
 * Example 6: app.changeActionState("tool-pen-line-style", "cust: 1 5 3 5")
 */
static int applib_changeActionState(lua_State* L) {
    const char* actionStr = luaL_checkstring(L, 1);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }
    auto optAction = Action_fromString(actionStr);
    if (!optAction) {
        return luaL_error(L, "Invalid action name: \"%s\"", actionStr);
    }
    Action action = optAction.value();

    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    auto* actionDB = control->getActionDatabase();
    GAction* gAction = G_ACTION(actionDB->getAction(action).get());

    auto* type = g_action_get_state_type(gAction);
    GVariant* state = lua_to_gvariant(L, 2, type);

    actionDB->fireChangeActionState(action, state);
    return 0;
}

/***
 * Get the action's state. For actions with state from an enum
 * (like ToolType, ToolSize, EraserSize, OrderChange) the return value should
 * be compared to the app.C table of constants for consistency between different
 * versions of Xournal++
 * @param action Action
 *
 * Example 1: if app.getActionState("select-tool") == app.C.Tool_text then
 *               print("Currently the text tool is selected")
 *            end
 * Example 2: app.getActionState("set-layout-vertical")    -- whether the layout is vertical or not
 * Example 3: app.getActionState("set-columns-or-rows")    -- number of columns (positive values) or rows (negative
 * values) Example 4: app.getActionState("tool-color")             -- current color Example 5:
 * app.getActionState("zoom")                   -- current zoom value Example 6:
 * app.getActionState("tool-pen-line-style")    -- current pen line style (as a string)
 */
static int applib_getActionState(lua_State* L) {
    const char* actionStr = luaL_checkstring(L, 1);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }
    auto optAction = Action_fromString(actionStr);
    if (!optAction) {
        return luaL_error(L, "Invalid action name: \"%s\"", actionStr);
    }
    Action action = optAction.value();
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    auto* actionDB = control->getActionDatabase();
    GAction* gAction = G_ACTION(actionDB->getAction(action).get());
    auto* state = g_action_get_state(gAction);
    auto* type = g_action_get_state_type(gAction);
    lua_push_gvariant(L, state, type);
    return 1;
}

/***
 * Activate the action, triggering callbacks. Actions with state from an enum
 * (like ToolType, ToolSize, EraserSize, OrderChange) should be accessed via the app.C
 * table of constants for consistency between different versions of Xournal++
 * @param action Action
 * @param state nil | any
 *
 * Example 1: app.activateAction("arrange-selection-order", app.C.OrderChange.bringForward)
 * Example 2: app.activateAction("setsquare")
 * Example 3: app.activateAction("tool-fill")
 */
static int applib_activateAction(lua_State* L) {
    const char* actionStr = luaL_checkstring(L, 1);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }
    auto optAction = Action_fromString(actionStr);
    if (!optAction) {
        return luaL_error(L, "Invalid action name: \"%s\"", actionStr);
    }
    Action action = optAction.value();
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    auto* actionDB = control->getActionDatabase();
    GAction* gAction = G_ACTION(actionDB->getAction(action).get());

    auto* type = g_action_get_parameter_type(gAction);
    GVariant* state = lua_to_gvariant(L, 2, type);
    if (state) {
        actionDB->fireActivateAction(action, state);
    } else {
        actionDB->fireActivateAction(action);
    }
    return 0;
}


/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_changeActionState or
 * applib_activateAction instead.
 *
 * @deprecated
 * Execute an UI action (usually internally called from Toolbar / Menu)
 * The argument consists of a Lua table with 3 keys: "action", "group" and "enabled"
 * The key "group" is currently only used for debugging purpose and can safely be omitted.
 * The key "enabled" is true by default.
 *
 * @param opts {action: string, enabled:boolean} options (`enabled` is `true` by default)
 *
 * Example 1: app.uiAction({["action"] = "ACTION_PASTE"})
 * pastes the clipboard content into the document
 *
 * Example 2: app.uiAction({["action"] = "ACTION_TOOL_DRAW_ELLIPSE", ["enabled"] = false})
 * turns off the Ellipse drawing type
 */
static int applib_uiAction(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);

    // discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "enabled");
    lua_getfield(L, 1, "action");
    // stack now has following:
    //    1 = {["action"] = "ACTION_GRID_SNAPPING", ["group"] = "GROUP_GRID_SNAPPING", ["enabled"] = true}
    //   -2 = true
    //   -1 = "ACTION_GRID_SNAPPING"

    bool enabled = lua_isboolean(L, -2) ? lua_toboolean(L, -2) : true;

    const char* actionStr = luaL_optstring(L, -1, nullptr);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }

    ActionBackwardCompatibilityLayer::actionPerformed(plugin->getControl(), actionStr, enabled);

    return 0;
}

/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_activateAction instead.
 *
 * @deprecated
 * Execute action from sidebar menu
 *
 * @param action string the desired action
 *
 * Example: app.sidebarAction("MOVE_DOWN")
 * moves down the current page or layer, depending on which sidebar tab is selected
 */
static int applib_sidebarAction(lua_State* L) {
    // Connect the context menu actions
    const std::map<std::string, Action> actionMapPage = {
            {"COPY", Action::DUPLICATE_PAGE},
            {"DELETE", Action::DELETE_PAGE},
            {"MOVE_UP", Action::MOVE_PAGE_TOWARDS_BEGINNING},
            {"MOVE_DOWN", Action::MOVE_PAGE_TOWARDS_END},
            {"NEW_BEFORE", Action::NEW_PAGE_BEFORE},
            {"NEW_AFTER", Action::NEW_PAGE_AFTER},
    };
    const std::map<std::string, Action> actionMapLayer = {
            {"COPY", Action::LAYER_COPY},
            {"DELETE", Action::LAYER_DELETE},
            {"MOVE_UP", Action::LAYER_MOVE_UP},
            {"MOVE_DOWN", Action::LAYER_MOVE_DOWN},
            {"MERGE_DOWN", Action::LAYER_MERGE_DOWN},
    };
    const char* actionStr = luaL_checkstring(L, 1);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    size_t tab = control->getSidebar()->getSelectedTab();

    if (tab == 0) {
        return luaL_error(L, "Currently selected sidebar tab does not have any actions");
    }

    const auto actionMap = (tab == 1) ? actionMapPage : actionMapLayer;
    auto pos = actionMap.find(actionStr);
    if (pos == actionMap.end()) {
        return luaL_error(L, "Unknown action: %s", actionStr);
    }

    auto* actionDB = control->getActionDatabase();
    actionDB->fireActivateAction(pos->second);

    return 0;
}

/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. No substitute needed.
 *
 * @deprecated
 * Get the index of the currently active sidebar-page.
 *
 * @return integer pageNr pageNr of the sidebar page
 *
 * Example: app.getSidebarPageNo() -- returns e.g. 1
 */
static int applib_getSidebarPageNo(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Sidebar* sidebar = plugin->getControl()->getSidebar();
    lua_pushinteger(L, as_signed(sidebar->getSelectedTab()) + 1);
    return 1;
}

/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. No substitute needed.
 *
 * @deprecated
 * Set the currently active sidebar-page by its index.
 *
 * @param pageNr integer pageNr of the sidebar page
 *
 * Look at src/core/gui/sidebar/Sidebar.cpp to find out which index corresponds to which page (e.g. currently 1 is the
 * page with the TOC/index if available). Note that indexing the sidebar-pages starts at 1 (as usual in lua).
 *
 * Example: app.setSidebarPageNo(3) -- sets the sidebar-page to preview Layer
 */
static int applib_setSidebarPageNo(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Sidebar* sidebar = plugin->getControl()->getSidebar();

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    if (!lua_isinteger(L, 1)) {
        return luaL_error(L, "Missing pageNo for setSidebarPageNo!");
    }

    auto page = static_cast<int>(lua_tointeger(L, 1));
    if (page <= 0) {
        lua_pushnil(L);
        lua_pushfstring(L, "Invalid pageNo (%d) provided!", page);
        return 2;
    }
    if (as_unsigned(page) > sidebar->getNumberOfTabs()) {
        lua_pushnil(L);
        lua_pushfstring(L, "Invalid pageNo (%d >= %d) provided!", page, sidebar->getNumberOfTabs());
        return 2;
    }

    sidebar->setSelectedTab(as_unsigned(page) - 1);
    return 0;
}

/**
 * THIS FUNCTION IS DEPRECATED AND WILL BE REMOVED SOON. Use applib_activateAction instead.
 *
 * @deprecated
 * Execute action from layer controller
 *
 * @param action string the desired action
 *
 * Example: app.layerAction("ACTION_DELETE_LAYER")
 * deletes the current layer
 */
static int applib_layerAction(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);

    const char* actionStr = luaL_checkstring(L, 1);
    if (actionStr == nullptr) {
        return luaL_error(L, "Missing action!");
    }
    ActionBackwardCompatibilityLayer::actionPerformed(plugin->getControl(), actionStr, true);

    return 0;
}

/**
 * Show the floating toolbox at the specified coordinates relative to the main window
 *
 * @param x integer x coordinate relative to main window
 * @param y integer y coordinate relative to main window
 *
 * Example: app.showFloatingToolbox(100, 200)
 * Shows the floating toolbox at position (100, 200) relative to the main window
 *
 * Note: Coordinates are automatically clamped to window bounds.
 */
static int applib_showFloatingToolbox(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    int x = static_cast<int>(luaL_checkinteger(L, 1));
    int y = static_cast<int>(luaL_checkinteger(L, 2));

    plugin->getControl()->showFloatingToolbox(x, y);
    return 0;
}

/**
 * Helper function to handle a allowUndoRedoAction string parameter. allowUndoRedoAction can take the following values:
 * - "grouped": the elements get a single undo-redo-action
 * - "individual" each of the elements get an own undo-redo-action
 * - "none": no undo-redo-action will be inserted
 * If an invalid value is being passed as allowUndoRedoAction this function errors.
 * If there are no elements emits a warning and does not add an UndoAction.
 */
static int handleUndoRedoActionHelper(lua_State* L, Control* control, const char* allowUndoRedoAction,
                                      const std::vector<const Element*>& elements) {
    if (elements.empty()) {
        g_warning("No elements, therefore not adding an undo action");
        return 0;
    }
    if (strcmp("grouped", allowUndoRedoAction) == 0) {
        PageRef const& page = control->getCurrentPage();
        Layer* layer = page->getSelectedLayer();
        UndoRedoHandler* undo = control->getUndoRedoHandler();
        undo->addUndoAction(std::make_unique<InsertsUndoAction>(page, layer, elements));
    } else if (strcmp("individual", allowUndoRedoAction) == 0) {
        PageRef const& page = control->getCurrentPage();
        Layer* layer = page->getSelectedLayer();
        UndoRedoHandler* undo = control->getUndoRedoHandler();
        for (const Element* element: elements) {
            undo->addUndoAction(std::make_unique<InsertUndoAction>(page, layer, element));
        }
    } else if (strcmp("none", allowUndoRedoAction) == 0) {
        g_warning("Not allowing undo/redo action.");
    } else {
        return luaL_error(L, "Unrecognized undo/redo option: %s", allowUndoRedoAction);
    }
    return 0;
}


/**
 * Helper function for API adding elements. Empties the stack and then pushes the pointers
 * to all elements in the given vector into a table on the stack.
 */
static void refsHelper(lua_State* L, std::vector<const Element*> elements) {
    lua_settop(L, 0);
    lua_newtable(L);
    size_t count = 0;
    for (const Element* element: elements) {
        lua_pushinteger(L, strict_cast<lua_Integer>(++count));                           // index
        lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(element)));  // value
        lua_settable(L, -3);                                                             // insert
    }
}

/**
 * Helper function for addStroke API. Parses pen settings from API call, taking
 * in a Stroke and a chosen Layer, sets the pen settings, and applies the stroke.
 */
static void addStrokeHelper(lua_State* L, std::unique_ptr<Stroke> stroke) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    PageRef const& page = ctrl->getCurrentPage();
    Layer* layer = page->getSelectedLayer();

    std::string size;
    double thickness;
    int fillOpacity;
    bool filled;
    Color color;
    std::string lineStyle;
    ToolHandler* toolHandler;
    const char* tool;
    std::string allowUndoRedoAction;

    // Get attributes.
    lua_getfield(L, -1, "tool");
    lua_getfield(L, -2, "width");
    lua_getfield(L, -3, "color");
    lua_getfield(L, -4, "fill");
    lua_getfield(L, -5, "lineStyle");
    // stack now has following:
    //   -6 = table
    //   -5 = tool
    //   -4 = width
    //   -3 = color
    //   -2 = fill
    //   -1 = lineStyle

    tool = luaL_optstring(L, -5, "");  // We're gonna need the tool type.

    toolHandler = ctrl->getToolHandler();

    // TODO: (willnilges) Handle DrawingType?
    // TODO: (willnilges) Break out Eraser functionality into a new API call.

    // Set tool type
    if (strcmp("highlighter", tool) == 0) {
        stroke->setToolType(StrokeTool::HIGHLIGHTER);

        size = toolSizeToString(toolHandler->getHighlighterSize());
        thickness = toolHandler->getToolThickness(TOOL_HIGHLIGHTER)[toolSizeFromString(size)];

        fillOpacity = toolHandler->getHighlighterFill();
        filled = toolHandler->getHighlighterFillEnabled();

        Tool& tool = toolHandler->getTool(TOOL_HIGHLIGHTER);
        color = tool.getColor();
    } else {
        if (!(strcmp("pen", tool) == 0)) {
            g_warning("%s", FC(_F("Unknown stroke type: \"{1}\", defaulting to pen") % tool));
        }
        stroke->setToolType(StrokeTool::PEN);

        size = toolSizeToString(toolHandler->getPenSize());
        thickness = toolHandler->getToolThickness(TOOL_PEN)[toolSizeFromString(size)];

        fillOpacity = toolHandler->getPenFill();
        filled = toolHandler->getPenFillEnabled();

        Tool& tool = toolHandler->getTool(TOOL_PEN);
        color = tool.getColor();
        lineStyle = StrokeStyle::formatStyle(tool.getLineStyle());
    }

    // Set width
    if (lua_isnumber(L, -4)) {  // Check if the width was provided
        stroke->setWidth(lua_tonumber(L, -4));
    } else {
        stroke->setWidth(thickness);
    }

    // Set color
    if (lua_isinteger(L, -3)) {  // Check if the color was provided
        stroke->setColor(static_cast<Color>(static_cast<uint32_t>(as_unsigned(lua_tointeger(L, -3)))));
    } else {
        stroke->setColor(color);
    }

    // Set fill
    if (lua_isinteger(L, -2)) {  // Check if fill settings were provided
        stroke->setFill(static_cast<int>(lua_tointeger(L, -2)));
    } else if (filled) {
        stroke->setFill(fillOpacity);
    } else {
        stroke->setFill(-1);  // No fill
    }

    // Set line style
    if (lua_isstring(L, -1)) {  // Check if line style settings were provided
        stroke->setLineStyle(StrokeStyle::parseStyle(lua_tostring(L, -1)));
    } else {
        stroke->setLineStyle(StrokeStyle::parseStyle(lineStyle.data()));
    }

    // stack cleanup is needed as this is a helper function
    lua_pop(L, 5);  // Finally done with all that Lua data.

    // Add the stroke
    {
        std::lock_guard lock(*ctrl->getDocument());
        layer->addElement(std::move(stroke));
    }
    return;
}

/**
 * Given a table containing a series of splines, draws a batch of strokes on the canvas.
 * Expects a table of tables containing eight coordinate pairs, along with attributes of the stroke.
 *
 * @param opts {splines:{coordinates:number[], tool:string, width:number, color:integer, fill:number,
 * linestyle:string}[], allowUndoRedoAction:string}
 * @return lightuserdata[] references to the created strokes
 *
 * Required Arguments: splines
 * Optional Arguments: pressure, tool, width, color, fill, lineStyle
 *
 * If optional arguments are not provided, the specified tool settings are used.
 * If the tool is not provided, the current pen settings are used.
 * The only tools supported are Pen and Highlighter.
 *
 * The function expects 8 points per spline segment. Due to the nature of cubic
 * splines, you must pass your points in a repeating pattern:
 * startX, startY, ctrl1X, ctrl1Y, ctrl2X, ctrl2Y, endX, endY, startX, startY, ...
 *
 * The function checks that the length of the coordinate table is divisible by eight, and will throw
 * an error if it is not.
 *
 * Example: local refs = app.addSplines({
 *            ["splines"] = { -- The outer table is a table of strokes
 *                ["coordinates"] = { -- Each inner table is a coord stream that represents SplineSegments that can be
 * assembled into a stroke
 *                  [1] = 880.0, // Every eight coordinates (4 pairs) is a SplineSegment
 *                  [2] = 874.0,
 *                  [3] = 881.3295,
 *                  [4] = 851.5736,
 *                  [5] = 877.2915,
 *                  [6] = 828.2946,
 *                  [7] = 875.1697,
 *                  [8] = 806.0,
 *                  ... -- A spline can be made up of as many SplineSegments as is necessary.
 *                },
 *                -- Tool options are also specified per-stroke
 *                ["width"] = 1.4,
 *                ["color"] = 0xff0000,
 *                ["fill"] = 0,
 *                ["tool"] = "pen",
 *                ["lineStyle"] = "plain"
 *            },
 *            ["allowUndoRedoAction"] = "grouped", -- Each batch of splines can be grouped into one undo/redo action (or
 * "individual" or "none")
 *        })
 */
static int applib_addSplines(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    std::vector<const Element*> strokes;
    const char* allowUndoRedoAction;

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "splines");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing spline table!");
    }

    // stack now has following:
    //  1 = table arg
    // -1 = splines

    size_t numSplines = lua_rawlen(L, -1);
    for (size_t a = 1; a <= numSplines; a++) {
        std::vector<double> coordStream;
        auto stroke = std::make_unique<Stroke>();
        // Get coordinates
        lua_pushinteger(L, as_signed(a));
        lua_gettable(L, -2);                 // get current spline from splines table
        lua_getfield(L, -1, "coordinates");  // get coordinates of the current spline
        if (!lua_istable(L, -1)) {
            return luaL_error(L, "Missing coordinate table!");
        }
        size_t numCoords = lua_rawlen(L, -1);
        for (size_t b = 1; b <= numCoords; b++) {
            lua_pushinteger(L, as_signed(b));
            lua_gettable(L, -2);  // get current coordinate from coordinates
            double point = lua_tonumber(L, -1);
            coordStream.push_back(point);  // Each segment is going to have multiples of 8 points.
            lua_pop(L, 1);                 // cleanup fetched coordinate
        }
        // pop value + copy of key, leaving original key
        lua_pop(L, 1);  // cleanup coordinates table
        // Handle those points
        // Check if the list is divisible by 8.
        if (coordStream.size() % 8 != 0) {
            return luaL_error(L, "Point table incomplete!");
        }

        // Now take that gigantic list of splines and create SplineSegments out of them.
        long unsigned int i = 0;
        while (i < coordStream.size()) {
            // start, ctrl1, ctrl2, end
            Point start = Point(coordStream.at(i), coordStream.at(i + 1), Point::NO_PRESSURE);
            Point ctrl1 = Point(coordStream.at(i + 2), coordStream.at(i + 3), Point::NO_PRESSURE);
            Point ctrl2 = Point(coordStream.at(i + 4), coordStream.at(i + 5), Point::NO_PRESSURE);
            Point end = Point(coordStream.at(i + 6), coordStream.at(i + 7), Point::NO_PRESSURE);
            i += 8;
            SplineSegment segment = SplineSegment(start, ctrl1, ctrl2, end);
            std::list<Point> raster = segment.toPointSequence();
            for (Point point: raster) {
                stroke->addPoint(point);
            }
            // TODO: (willnilges) Is there a way we can get Pressure with Splines?
        }

        if (stroke->getPointCount() >= 2) {
            // Finish building the Stroke and apply it to the layer.
            strokes.push_back(stroke.get());
            addStrokeHelper(L, std::move(stroke));
        } else {
            g_warning("Stroke shorter than two points. Discarding. (Has %zu)", stroke->getPointCount());
        }
        // Onto the next stroke
        lua_pop(L, 1);  // cleanup current spline
    }

    // Stack is now the same as it was on entry to this function
    lua_pop(L, 1);  // cleanup splines table

    // stack now has following:
    //  1 = table arg

    // Check how the user wants to handle undoing
    lua_getfield(L, 1, "allowUndoRedoAction");
    allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    lua_pop(L, 1);
    handleUndoRedoActionHelper(L, ctrl, allowUndoRedoAction, strokes);

    refsHelper(L, strokes);
    return 1;
}

/**
 * Given a table of sets of points, draws a batch of strokes on the canvas.
 * Expects three tables of equal length: one for X, one for Y, and one for
 * stroke pressure, along with attributes of the stroke. Each stroke has
 * attributes handled individually.
 *
 * @param opts {strokes:{X:number[], Y:number[], pressure:number[], tool:string, width:number, color:integer,
 * fill:number, linestyle:string}[], allowUndoRedoAction:string}
 * @return lightuserdata[] references to the created strokes
 *
 * Required Arguments: X, Y
 * Optional Arguments: pressure, tool, width, color, fill, lineStyle
 *
 * If optional arguments are not provided, the specified tool settings are used.
 * If the tool is not provided, the current pen settings are used.
 * The only tools supported are Pen and Highlighter.
 *
 * The function checks for consistency among table lengths, and throws an
 * error if there is a discrepancy
 *
 * Example:
 *
 * local refs = app.addStrokes({
 *     ["strokes"] = { -- The outer table is a table of strokes
 *         {   -- Inside a stroke are three tables of equivalent length that represent a series of points
 *             ["x"]        = { [1] = 110.0, [2] = 120.0, [3] = 130.0, ... },
 *             ["y"]        = { [1] = 200.0, [2] = 205.0, [3] = 210.0, ... },
 *             ["pressure"] = { [1] = 0.8,   [2] = 0.9,   [3] = 1.1, ... },
 *             -- Each stroke has individually handled options
 *             ["tool"] = "pen",
 *             ["width"] = 3.8,
 *             ["color"] = 0xa000f0,
 *             ["fill"] = 0,
 *             ["lineStyle"] = "solid",
 *         },
 *         {
 *             ["x"]        = { [1] = 310.0, [2] = 320.0, [3] = 330.0, ... },
 *             ["y"]        = { [1] = 300.0, [2] = 305.0, [3] = 310.0, ... },
 *             ["pressure"] = { [1] = 3.0,   [2] = 3.0,   [3] = 3.0, ... },
 *             ["tool"] = "pen",
 *             ["width"] = 1.21,
 *             ["color"] = 0x808000,
 *             ["fill"] = 0,
 *             ["lineStyle"] = "solid",
 *         },
 *         {
 *             ["x"]        = { [1] = 27.0,  [2] = 28.0,  [3] = 30.0, ... },
 *             ["y"]        = { [1] = 100.0, [2] = 102.3, [3] = 102.5, ... },
 *             ["pressure"] = { [1] = 1.0,   [2] = 1.0,   [3] = 1.0, ... },
 *             ["tool"] = "pen",
 *             ["width"] = 1.0,
 *             ["color"] = 0x00aaaa,
 *             ["fill"] = 0,
 *             ["lineStyle"] = "dashdot",
 *         },
 *     },
 *     ["allowUndoRedoAction"] = "grouped", -- Each batch of strokes can be grouped into one undo/redo action (or
 * "individual" or "none")
 * })
 */
static int applib_addStrokes(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    std::vector<const Element*> strokes;
    const char* allowUndoRedoAction;

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "strokes");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing stroke table!");
    }

    // stack now has following:
    //  1 = table arg
    // -1 = strokes

    size_t numStrokes = lua_rawlen(L, -1);
    for (size_t a = 1; a <= numStrokes; a++) {
        std::vector<double> xStream;
        std::vector<double> yStream;
        std::vector<double> pressureStream;
        auto stroke = std::make_unique<Stroke>();

        // Fetch table of X values from the Lua stack
        lua_pushinteger(L, as_signed(a));
        lua_gettable(L, -2);  // get current stroke

        lua_getfield(L, -1, "x");  // get x array of current stroke
        if (!lua_istable(L, -1)) {
            return luaL_error(L, "Missing X-Coordinate table!");
        }
        size_t xPoints = lua_rawlen(L, -1);
        for (size_t b = 1; b <= xPoints; b++) {
            lua_pushinteger(L, as_signed(b));
            lua_gettable(L, -2);  // get current x-Coordinate
            double value = lua_tonumber(L, -1);
            xStream.push_back(value);
            lua_pop(L, 1);  // cleanup x-Coordinate
        }
        lua_pop(L, 1);  // cleanup x array

        // Fetch table of Y values form the Lua stack
        lua_getfield(L, -1, "y");  // get y array of current stroke
        if (!lua_istable(L, -1)) {
            return luaL_error(L, "Missing Y-Coordinate table!");
        }
        size_t yPoints = lua_rawlen(L, -1);
        for (size_t b = 1; b <= yPoints; b++) {
            lua_pushinteger(L, as_signed(b));
            lua_gettable(L, -2);  // get current y-Coordinate
            double value = lua_tonumber(L, -1);
            yStream.push_back(value);
            lua_pop(L, 1);  // cleanup y-Coordinate
        }
        lua_pop(L, 1);  // cleanup y array

        // Fetch table of pressure values from the Lua stack
        lua_getfield(L, -1, "pressure");
        if (lua_istable(L, -1)) {
            size_t pressurePoints = lua_rawlen(L, -1);
            for (size_t b = 1; b <= pressurePoints; b++) {
                lua_pushinteger(L, as_signed(b));
                lua_gettable(L, -2);  // get current pressure
                double value = lua_tonumber(L, -1);
                pressureStream.push_back(value);
                lua_pop(L, 1);  // cleanup pressure
            }
        }

        lua_pop(L, 1);  // cleanup pressure array

        // Handle those points
        // Make sure all vectors are the same length.
        if (xStream.size() != yStream.size()) {
            return luaL_error(L, "X and Y vectors are not equal length!");
        }
        if (xStream.size() != pressureStream.size() && pressureStream.size() > 0) {
            return luaL_error(L, "Pressure vector is not equal length!");
        }

        // Check and make sure there's enough points (need at least 2)
        if (xStream.size() < 2) {
            g_warning("Stroke shorter than two points. Discarding. (Has %zu/2)", xStream.size());
            return 1;
        }
        // Add points to the stroke. Include pressure, if it exists.
        if (pressureStream.size() > 0) {
            for (long unsigned int i = 0; i < xStream.size(); i++) {
                Point myPoint = Point(xStream.at(i), yStream.at(i), pressureStream.at(i));
                stroke->addPoint(myPoint);
            }
        } else {
            for (long unsigned int i = 0; i < xStream.size(); i++) {
                Point myPoint = Point(xStream.at(i), yStream.at(i), Point::NO_PRESSURE);
                stroke->addPoint(myPoint);
            }
        }

        // Finish building the Stroke and apply it to the layer.
        strokes.push_back(stroke.get());
        addStrokeHelper(L, std::move(stroke));
        // Onto the next stroke
        lua_pop(L, 1);  // cleanup stroke table
    }

    // stack now has following:
    //  1 = table arg
    // -1 = strokes

    // Check how the user wants to handle undoing
    lua_getfield(L, 1, "allowUndoRedoAction");
    allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    if (strcmp("grouped", allowUndoRedoAction) == 0) {
        PageRef const& page = ctrl->getCurrentPage();
        Layer* layer = page->getSelectedLayer();
        UndoRedoHandler* undo = ctrl->getUndoRedoHandler();
        undo->addUndoAction(std::make_unique<InsertsUndoAction>(page, layer, strokes));
    } else if (strcmp("individual", allowUndoRedoAction) == 0) {
        PageRef const& page = ctrl->getCurrentPage();
        Layer* layer = page->getSelectedLayer();
        UndoRedoHandler* undo = ctrl->getUndoRedoHandler();
        for (const Element* element: strokes) {
            undo->addUndoAction(std::make_unique<InsertUndoAction>(page, layer, element));
        }
    } else if (strcmp("none", allowUndoRedoAction) == 0)
        g_warning("Not allowing undo/redo action.");
    else {
        return luaL_error(L, "Unrecognized undo/redo option: %s", allowUndoRedoAction);
    }
    refsHelper(L, strokes);
    return 1;
}

/**
 * Adds textboxes as specified to the current layer.
 *
 * Global parameters:
 *   - texts table: array of text-parameter-tables
 *   - allowUndoRedoAction string: Decides how the change gets introduced into the undoRedo action list "individual",
 * "grouped" or "none"
 *
 * @param opts {texts:{text:string, font:{name:string, size:number}, color:integer, x:number, y:number,
 * wrap:number|nil}[], allowUndoRedoAction:string}
 * @return lightuserdata[] references to the created text elements
 *
 * Parameters per textbox:
 *   - text string: content of the textbox (required)
 *   - font table {name string, size number} (default: currently configured font/size from the settings)
 *   - color integer: RGB hex code for the text-color (default: color of text tool)
 *   - x number: x-position of the box (upper left corner) (required)
 *   - y number: y-position of the box (upper left corner) (required)
 *   - wrap number|nil: width of the wrap (default: no wrap)
 *
 * Example:
 *
 * local refs = app.addTexts{texts={
 *   {
 *     text="Hello World",
 *     font={name="Noto Sans Mono Medium", size=8.0},
 *     color=0x1259b9,
 *     x = 50.0,
 *     y = 50.0,
 *   },
 *   {
 *     text="Testing some long text that may need wrapping",
 *     font={name="Noto Sans Mono Medium", size=8.0},
 *     color=0x0,
 *     x = 150.0,
 *     y = 50.0,
 *     wrap = 200.0,
 *   },
 * }
 */
static int applib_addTexts(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef const& page = control->getCurrentPage();
    Layer* layer = page->getSelectedLayer();
    Settings* settings = control->getSettings();

    std::vector<const Element*> texts;

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "texts");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing text table!");
    }

    // stack now has following:
    //  1 = table arg
    // -1 = texts array

    // get default color
    ToolHandler* toolHandler = control->getToolHandler();
    Tool& tool = toolHandler->getTool(TOOL_TEXT);
    Color default_color = tool.getColor();
    // default font
    XojFont& default_font = settings->getFont();

    size_t numTexts = lua_rawlen(L, -1);
    for (size_t a = 1; a <= numTexts; a++) {
        auto text = std::make_unique<Text>();

        // Fetch table of X values from the Lua stack
        lua_pushinteger(L, as_signed(a));
        lua_gettable(L, -2);  // get current text
        luaL_checktype(L, -1, LUA_TTABLE);

        lua_getfield(L, -1, "text");

        // handle font table
        lua_getfield(L, -2, "font");  // {name="", size=0}
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "name");
            lua_getfield(L, -2, "size");
        } else if (lua_isnil(L, -1)) {
            // push two dummy values if font is unset/no table
            lua_pushnil(L);
            lua_pushnil(L);
        } else {
            return luaL_error(L, "'font' value must be a table!");
        }

        lua_getfield(L, -5, "color");
        lua_getfield(L, -6, "x");
        lua_getfield(L, -7, "y");
        lua_getfield(L, -8, "wrap");

        // stack now has following:
        //    1 = global params table
        //   -10 = texts array
        //   -9 = current text-params table
        //   -8 = text
        //   -7 = font-table
        //   -6 = fontname
        //   -5 = fontsize
        //   -4 = color
        //   -3 = x
        //   -2 = y
        //   -1 = wrap

        if (!lua_isstring(L, -8)) {
            return luaL_error(L, "Missing text!/'text' must be a string");
        }
        text->setText(lua_tostring(L, -8));

        XojFont font{};
        font.setName(luaL_optstring(L, -6, default_font.getName().c_str()));
        font.setSize(luaL_optnumber(L, -5, default_font.getSize()));
        text->setFont(font);

        if (lua_isinteger(L, -4)) {  // Check if the color was provided
            uint32_t color = static_cast<uint32_t>(as_unsigned(lua_tointeger(L, -4)));
            if (color > 0xffffff) {
                std::stringstream msg;
                msg << "Color 0x" << std::hex << color << " is no valid RGB color.";
                return luaL_error(L, msg.str().c_str());  // luaL_error does not support %x for hex numbers
            }
            text->setColor(Color(color | 0xff000000U));
        } else if (lua_isnil(L, -4)) {
            text->setColor(default_color);
        } else {
            return luaL_error(L, "'color' must be an integer/hex-code or unset");
        }

        if (!lua_isnumber(L, -3)) {  // Check if x was provided
            return luaL_error(L, "Missing X-Coordinate!/must be a number");
        }
        if (!lua_isnumber(L, -2)) {  // Check if y was provided
            return luaL_error(L, "Missing Y-Coordinate!/must be a number");
        }
        text->move(lua_tonumber(L, -3), lua_tonumber(L, -2));

        text->setWrap(luaL_optnumber(L, -1, Text::NO_WRAP));

        lua_pop(L, 9);  // remove values read out from the text table + text-table itself

        // Finish building the Text and apply it to the layer.
        texts.push_back(text.get());
        {
            std::lock_guard lock(*control->getDocument());
            layer->addElement(std::move(text));
        }
        // Onto the next text
    }

    // stack now has following:
    //  1 = table arg
    // -1 = texts array


    lua_getfield(L, 1, "allowUndoRedoAction");
    const char* allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    lua_pop(L, 1);
    handleUndoRedoActionHelper(L, control, allowUndoRedoAction, texts);

    refsHelper(L, texts);
    return 1;
}

/**
 * Asynchronously adds rendered LaTeX elements as specified to the current layer.
 *
 * Global parameters:
 *   - texItems table: array of TeX-parameter-tables
 *   - cb function: Callback function run after a TexImage has been added
 *   - allowUndoRedoAction string: Decides how the change gets introduced into the undoRedo action list "individual",
 * "grouped" or "none"

 * @param opts {texItems:{formula:string, color:integer, x:number, y:number, width:number|nil, height:number|nil}[],
 * cb:function, allowUndoRedoAction:string}
 *
 * Parameters per texImage:
 *   - formula string: the tex formula (required)
 *   - color integer: RGB hex code for the text-color (default: color of latex tool)
 *   - x number: x-position of the box (upper left corner) (required)
 *   - y number: y-position of the box (upper left corner) (required)
 *   - width number: the width (default: auto)
 *   - height number: the height (default: auto)
 *
 * cb: callback function({userdata|string}[]) to call when all TexImages have been added
 *     The argument passed to the callback function is an array of the same size (and order)
 *     as texItems, consisting of references to the TexImages and error messages/Tex generator outputs
 *
 * Example:
 *
 *   local texItems = {
 *       {
 *        formula = [[\int_a^b f(x)\ dx]],
 *        x=100,
 *        y=50,
 *        color=0x990000
 *       },
 *       {
 *        formula = [[\mathrm{e}^{i\pi} + 1 = 0]],
 *        x=100,
 *        y=100,
 *        color=0x006600,
 *        height=50,
 *       },
 *   }
 *
 *   app.addTexImages{
 *       texItems=texItems,
 *       cb=function(tbl)
 *              for no, ref_or_msg in ipairs(tbl) do
 *                  if type(ref_or_msg) == "userdata" then
 *                      print("Added TexImage: ", no)
 *                      print("Address: ", ref_or_msg)
 *                  else
 *                      print("An error occured with item: ", no)
 *                      print("TeX generator output: ", ref_or_msg)
 *                  end
 *              end
 *              app.refreshPage()
 *          end
 *   }
 */
static int applib_addTexImages(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef const& page = control->getCurrentPage();
    Layer* layer = page->getSelectedLayer();

    // get default color
    ToolHandler* toolHandler = control->getToolHandler();
    Tool& tool = toolHandler->getTool(TOOL_LATEX);
    Color default_color = tool.getColor();

    auto texItems = std::make_shared<std::vector<Element const*>>();

    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "cb");
    if (!lua_isfunction(L, -1)) {
        return luaL_error(L, "Missing callback function!/'cb' must be a function!");
    }
    int callbackRef =
            luaL_ref(L, LUA_REGISTRYINDEX);  // stores the function in the Lua registry and pops it from the stack

    // Check how the user wants to handle undoing
    lua_getfield(L, 1, "allowUndoRedoAction");
    std::string allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    if (allowUndoRedoAction != "grouped" && allowUndoRedoAction != "individual" && allowUndoRedoAction != "none") {
        return luaL_error(L, "Unrecognized undo/redo option: %s", allowUndoRedoAction.c_str());
    }
    lua_pop(L, 1);


    lua_getfield(L, 1, "texItems");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing texItems table!");
    }

    const size_t numItems = lua_rawlen(L, -1);
    auto args = std::make_shared<std::vector<std::variant<std::string, TexImage*>>>(numItems, nullptr);
    auto texImagesOwn = std::make_shared<std::vector<std::unique_ptr<TexImage>>>();
    texImagesOwn->resize(numItems);
    auto count = std::make_shared<size_t>(0);

    for (size_t index = 1; index <= numItems; index++) {
        lua_pushinteger(L, as_signed(index));
        lua_gettable(L, -2);
        luaL_checktype(L, -1, LUA_TTABLE);

        lua_getfield(L, -1, "formula");
        lua_getfield(L, -2, "x");
        lua_getfield(L, -3, "y");
        lua_getfield(L, -4, "width");
        lua_getfield(L, -5, "height");
        lua_getfield(L, -6, "color");

        // stack now has following:
        //    1 = global params table
        //   -8 = textItems array
        //   -7 = current tex-params table
        //   -6 = formula
        //   -5 = x
        //   -4 = y
        //   -3 = width
        //   -2 = height
        //   -1 = color

        if (!lua_isstring(L, -6)) {
            return luaL_error(L, "Missing formula!/'formula' must be a string");
        }
        std::string formula = lua_tostring(L, -6);

        if (!lua_isnumber(L, -5)) {
            return luaL_error(L, "Missing X-Coordinate!/must be a number");
        }
        double x = lua_tonumber(L, -5);

        if (!lua_isnumber(L, -4)) {
            return luaL_error(L, "Missing Y-Coordinate!/must be a number");
        }
        double y = lua_tonumber(L, -4);

        if (!lua_isnil(L, -3) && !lua_isnumber(L, -3)) {
            return luaL_error(L, "'width' must be a number or unset");
        }
        double width = luaL_optnumber(L, -3, 0);

        if (!lua_isnil(L, -2) && !lua_isnumber(L, -2)) {
            return luaL_error(L, "'height' must be a number or unset");
        }
        double height = luaL_optnumber(L, -2, 0);

        Color col;
        if (lua_isinteger(L, -1)) {  // Check if the color was provided
            auto color = static_cast<uint32_t>(as_unsigned(lua_tointeger(L, -1)));
            if (color > 0xffffff) {
                std::stringstream msg;
                msg << "Color 0x" << std::hex << color << " is no valid RGB color.";
                return luaL_error(L, msg.str().c_str());  // luaL_error does not support %x for hex numbers
            }
            col = Color(color | 0xff000000U);
        } else if (lua_isnil(L, -3)) {
            col = default_color;
        } else {
            return luaL_error(L, "'color' must be an integer/hex-code or unset");
        }


        std::string errorMessage;

        LatexController::renderTexImage(
                control, formula, col,
                [control, texItems, index, numItems, plugin, callbackRef, x, y, allowUndoRedoAction, width, height,
                 args, texImagesOwn, count, page, layer](CallbackArg arg) {
                    if (std::holds_alternative<std::string>(arg)) {
                        std::string msg = std::get<std::string>(arg);
                        if (msg.empty()) {
                            msg = "TexItem could not be added";
                        }
                        args->at(index - 1) = msg;
                    } else {
                        auto texImage = std::get<std::unique_ptr<TexImage>>(std::move(arg));
                        texImage->setOrigin(x, y);

                        const auto& box = texImage->getBoundingBox();
                        if (width != 0 && height != 0) {
                            texImage->setWidth(width);
                            texImage->setHeight(height);
                        } else if (height != 0) {
                            double ratio = box.width / box.height;
                            texImage->setHeight(height);
                            texImage->setWidth(box.width != 0 ? height * ratio : 10);
                        } else if (width != 0) {
                            const double ratio = box.height / box.width;
                            texImage->setWidth(width);
                            texImage->setHeight(box.height != 0 ? width * ratio : 10);
                        }
                        auto* texImagePtr = texImage.get();
                        texItems->push_back(texImagePtr);
                        texImagesOwn->at(index - 1) = std::move(texImage);
                        args->at(index - 1) = texImagePtr;
                    }
                    if (++(*count) == numItems) {
                        auto p = control->getDocument()->indexOf(page);
                        if (p == npos) {
                            g_warning("Page does not exist any more. Cannot insert TeX images");
                            plugin->unrefFunction(callbackRef);
                            return;
                        }
                        auto layers = page->getLayers();
                        if (std::find(layers.begin(), layers.end(), layer) == layers.end()) {
                            g_warning("Layer does not exist any more. Cannot insert TeX images");
                            plugin->unrefFunction(callbackRef);
                            return;
                        }

                        UndoRedoHandler* undo = control->getUndoRedoHandler();
                        {
                            std::lock_guard lock(*control->getDocument());
                            for (auto& img: *texImagesOwn) {
                                if (!img) {
                                    continue;
                                }
                                layer->addElement(std::move(img));
                            }
                        }
                        if (allowUndoRedoAction == "individual") {
                            for (auto& img: *texItems) {
                                undo->addUndoAction(std::make_unique<InsertUndoAction>(page, layer, img));
                            }
                        } else if (allowUndoRedoAction == "grouped") {
                            undo->addUndoAction(std::make_unique<InsertsUndoAction>(page, layer, *texItems));
                        }
                        plugin->callFunction(callbackRef, *args);
                        plugin->unrefFunction(callbackRef);
                    }
                },
                &errorMessage);

        if (!errorMessage.empty()) {
            return luaL_error(L, "%s", errorMessage.c_str());
        }
        lua_pop(L, 7);  // pop values read out from the texItems table + texItems-table itself
    }

    return 0;
}

/**
 * Returns a list of lua table of the texts (from current selection / current layer / current page / all pages).
 * When called with "page" to retrieve all elements on the current page, it also adds a field "layer" for the
 * layer containing the element, and when called with "all" it additionally adds a field "page" containing its page
 * index together with its layer (all of them being indexed from 1).
 *
 * Is mostly inverse to app.addTexts (except getTexts may also retrieve the width/height/page/layer of the textbox)
 *
 * @param type string "selection" or "layer" or "page" or "all"
 * @return {text:string, font:{name:string, size:number}, color:integer, x:number, y:number, wrap:number|nil,
 * width:number, height:number, ref:lightuserdata, page:number|nil, layer:number|nil}[] texts
 *
 * Required argument: type ("selection" or "layer" or "page" or "all")
 *
 * Example: local texts = app.getTexts("all")
 *
 * possible return value:
 * {
 *   {
 *     text = "Hello World",
 *     font = {
 *             name = "Noto Sans Mono Medium",
 *             size = 8.0,
 *            },
 *     color = 0x1259b9,
 *     x = 127.0,
 *     y = 70.0,
 *     width = 55.0,
 *     height = 23.0,
 *     ref = userdata: 0x5f644c0700d0
 *     page = 1, -- Only present when called with the "all" argument
 *     layer = 1, -- Only present when called with the "all" or "page" argument
 *   },
 *   {
 *     text = "Testing some long text that may need wrapping",
 *     font = {
 *             name = "Noto Sans Mono Medium",
 *             size = 8.0,
 *            },
 *     color = 0x0,
 *     x = 150.0,
 *     y = 70.0,
 *     wrap = 200.0,
 *     width = 55.0,
 *     height = 23.0,
 *     ref = userdata: 0x5f644c0701e8
 *     page = 2,
 *     layer = 1,
 *   },
 * }
 *
 */
static int applib_getTexts(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    std::string type = luaL_checkstring(L, 1);
    Control* control = plugin->getControl();

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TSTRING);

    auto lock = std::shared_lock(*control->getDocument());
    const auto& [err, elements] = getElementsFromHelper(control, type, ELEMENT_TEXT);
    if (err.has_value()) {
        return luaLErrorAfterUnlock(L, lock, err.value());
    }

    lua_newtable(L);  // create table of the elements
    int currTextNo = 0;

    // stack now has following:
    //  1 = type (string)
    // -1 = table of texts (to be returned)

    for (const auto [e, page_nb, layer]: elements) {
        auto* t = static_cast<const Text*>(e);
        lua_pushinteger(L, ++currTextNo);  // index for later (settable)
        lua_newtable(L);                   // create text table

        // stack now has following:
        //  1 = type (string)
        // -3 = table of texts (to be returned)
        // -2 = index of the current text
        // -1 = current text table

        lua_pushstring(L, t->getText().c_str());
        lua_setfield(L, -2, "text");  // add text to text element

        lua_newtable(L);  // font table to stack
        lua_pushstring(L, t->getFontName().c_str());
        lua_setfield(L, -2, "name");  // add font to text
        lua_pushnumber(L, t->getFontSize());
        lua_setfield(L, -2, "size");  // add size to text
        lua_setfield(L, -2, "font");  // insert font-table to text element

        lua_pushinteger(L, as_signed(uint32_t(t->getColor()) & 0xffffffU));
        lua_setfield(L, -2, "color");  // add color to text

        auto [x, y] = t->getOrigin();
        lua_pushnumber(L, x);
        lua_setfield(L, -2, "x");  // add x coordindate to text

        lua_pushnumber(L, y);
        lua_setfield(L, -2, "y");  // add y coordinate to text

        auto wrap = t->getWrap();
        if (wrap != Text::NO_WRAP) {
            lua_pushnumber(L, t->getWrap());
            lua_setfield(L, -2, "wrap");  // add wrap to text
        }

        const auto& box = t->getBoundingBox();
        lua_pushnumber(L, box.width);
        lua_setfield(L, -2, "width");  // add width to text

        lua_pushnumber(L, box.height);
        lua_setfield(L, -2, "height");  // add height to text

        lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(t)));
        lua_setfield(L, -2, "ref");

        if (layer.has_value()) {
            lua_pushinteger(L, as_signed(layer.value()));
            lua_setfield(L, -2, "layer");  // add layer to text
        }

        if (page_nb.has_value()) {
            lua_pushinteger(L, as_signed(page_nb.value()));
            lua_setfield(L, -2, "page");  // add page to text
        }

        lua_settable(L, -3);  // add text to elements
    }
    return 1;
}

/**
 * Adds url links as specified to the current layer.
 *
 * Global parameters:
 *   - links table: array of link-parameter-tables
 *   - allowUndoRedoAction string: Decides how the change gets introduced into the undoRedo action list "individual",
 * "grouped" or "none"
 *
 * @param opts {links:{text:string, url:string, alignment:integer|nil, font:{name:string, size:number}, color:integer,
 * x:number, y:number}[], allowUndoRedoAction:string}
 * @return lightuserdata[] references to the created link elements
 *
 * Parameters per link:
 *   - text string: displayed text (required)
 *   - url string: url this link refers to (required)
 *   - alignment integer: text alignment, use app.C.Alignment_* (default: app.C.Alignment_left = 0)
 *   - font table {name string, size number} (default: currently configured font/size from the settings)
 *   - color integer: RGB hex code for the text-color (default: color of text tool)
 *   - x number: x-position of the box (upper left corner) (required)
 *   - y number: y-position of the box (upper left corner) (required)
 *
 * Example:
 *
 * local refs = app.addLinks{links={
 *   {
 *     text="Xournal++ Website",
 *     url="https://xournalpp.github.io",
 *     alignment=app.C.Alignment_left,
 *     font={name="Noto Sans Mono Medium", size=8.0},
 *     color=0x1259b9,
 *     x = 50.0,
 *     y = 50.0,
 *   },
 *   {
 *     text="email address",
 *     url="mailto:admin@example.com",
 *     alignment=app.C.Alignment_center,
 *     font={name="Noto Sans Mono Medium", size=8.0},
 *     color=0x0,
 *     x = 150.0,
 *     y = 50.0,
 *   },
 * }
 */
static int applib_addLinks(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef const& page = control->getCurrentPage();
    Settings* settings = control->getSettings();

    std::vector<const Element*> links;

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "links");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing link table!");
    }

    // stack now has following:
    //  1 = table arg
    // -1 = links array

    // get default color
    ToolHandler* toolHandler = control->getToolHandler();
    Tool& tool = toolHandler->getTool(TOOL_LINK);
    Color default_color = tool.getColor();
    // default font
    XojFont& default_font = settings->getFont();

    size_t numLinks = lua_rawlen(L, -1);
    for (size_t a = 1; a <= numLinks; a++) {
        auto link = std::make_unique<Link>();

        // Fetch table of X values from the Lua stack
        lua_pushinteger(L, as_signed(a));
        lua_gettable(L, -2);  // get current link
        luaL_checktype(L, -1, LUA_TTABLE);

        lua_getfield(L, -1, "text");
        lua_getfield(L, -2, "url");
        lua_getfield(L, -3, "alignment");

        // handle font table
        lua_getfield(L, -4, "font");  // {name="", size=0}
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "name");
            lua_getfield(L, -2, "size");
        } else if (lua_isnil(L, -1)) {
            // push two dummy values if font is unset/no table
            lua_pushnil(L);
            lua_pushnil(L);
        } else {
            return luaL_error(L, "'font' value must be a table!");
        }

        lua_getfield(L, -7, "color");
        lua_getfield(L, -8, "x");
        lua_getfield(L, -9, "y");

        // stack now has following:
        //    1 = global params table
        //   -11 = links array
        //   -10 = current link-params table
        //   -9 = text
        //   -8 = url
        //   -7 = alignment
        //   -6 = font-table
        //   -5 = fontname
        //   -4 = fontsize
        //   -3 = color
        //   -2 = x
        //   -1 = y

        if (!lua_isstring(L, -9)) {
            return luaL_error(L, "Missing text!/'text' must be a string");
        }
        link->setText(lua_tostring(L, -9));

        if (!lua_isstring(L, -8)) {
            return luaL_error(L, "Missing url!/'url' must be a string");
        }
        link->setUrl(lua_tostring(L, -8));

        link->setAlignment(static_cast<TextAlignment::Value>(luaL_optinteger(L, -7, TextAlignment::LEFT)));

        XojFont font{};
        font.setName(luaL_optstring(L, -5, default_font.getName().c_str()));
        font.setSize(luaL_optnumber(L, -4, default_font.getSize()));
        link->setFont(font);

        if (lua_isinteger(L, -3)) {  // Check if the color was provided
            uint32_t color = static_cast<uint32_t>(as_unsigned(lua_tointeger(L, -3)));
            if (color > 0xffffff) {
                std::stringstream msg;
                msg << "Color 0x" << std::hex << color << " is no valid RGB color.";
                return luaL_error(L, msg.str().c_str());  // luaL_error does not support %x for hex numbers
            }
            link->setColor(Color(color | 0xff000000U));
        } else if (lua_isnil(L, -3)) {
            link->setColor(default_color);
        } else {
            return luaL_error(L, "'color' must be an integer/hex-code or unset");
        }

        if (!lua_isnumber(L, -2)) {  // Check if x was provided
            return luaL_error(L, "Missing X-Coordinate!/must be a number");
        }
        if (!lua_isnumber(L, -1)) {  // Check if y was provided
            return luaL_error(L, "Missing Y-Coordinate!/must be a number");
        }
        link->setTransformation(xoj::util::Matrix::TRANSLATION(lua_tonumber(L, -2), lua_tonumber(L, -1)));

        lua_pop(L, 10);  // remove values read out from the link table + link-table itself

        // Finish building the Link and apply it to the layer.
        links.push_back(link.get());
        {
            std::lock_guard lock(*control->getDocument());
            Layer* layer = page->getSelectedLayer();
            layer->addElement(std::move(link));
        }
        // Onto the next link
    }

    // stack now has following:
    //  1 = table arg
    // -1 = links array


    lua_getfield(L, 1, "allowUndoRedoAction");
    const char* allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    lua_pop(L, 1);
    handleUndoRedoActionHelper(L, control, allowUndoRedoAction, links);

    refsHelper(L, links);
    return 1;
}

/**
 * Returns a list of lua table of the url links (from current selection / current layer / current page / all pages).
 * When called with "page" to retrieve all elements on the current page, it also adds a field "layer" for the
 * layer containing the element, and when called with "all" it additionally adds a field "page" containing its page
 * index together with its layer (all of them being indexed from 1).
 *
 * Is mostly inverse to app.addLinks (except getLinks may also retrieve the width/height/page/layer of the link box)
 *
 * @param type string "selection" or "layer" or "page" or "all"
 * @return {text:string, url:string, alignment:integer, font:{name:string, size:number}, color:integer, x:number,
 * y:number, width:number, height:number, ref:lightuserdata, page:number|nil, layer:number|nil}[] links
 *
 * Required argument: type ("selection" or "layer" or "page" or "all")
 *
 * Example: local links = app.getLinks("all")
 *
 * possible return value:
 * {
 *   {
 *     text = "Xournal++ Website",
 *     url  = "https://xournalpp.github.io",
 *     alignment = 0,  -- app.C.Alignment_left
 *     font = {
 *             name = "Noto Sans Mono Medium",
 *             size = 8.0,
 *            },
 *     color = 0x1259b9,
 *     x = 50.0,
 *     y = 50.0,
 *     width = 89.0,
 *     height = 16.0,
 *     ref = userdata: 0x5f644c0700d0
 *     page = 1, -- Only present when called with the "all" argument
 *     layer = 1, -- Only present when called with the "all" or "page" argument
 *   },
 *   {
 *     text = "email address",
 *     url  = "mailto:admin@example.com",
 *     alignment = 1 -- app.C.Alignment_center
 *     font = {
 *             name = "Noto Sans Mono Medium",
 *             size = 8.0,
 *            },
 *     color = 0x0,
 *     x = 150.0,
 *     y = 50.0,
 *     width = 69.0,
 *     height = 16.0,
 *     ref = userdata: 0x5f644c0701e8
 *     page = 2,
 *     layer = 1,
 *   },
 * }
 *
 */
static int applib_getLinks(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    std::string type = luaL_checkstring(L, 1);
    Control* control = plugin->getControl();

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TSTRING);

    auto lock = std::shared_lock(*control->getDocument());
    const auto& [err, elements] = getElementsFromHelper(control, type, ELEMENT_LINK);
    if (err.has_value()) {
        return luaLErrorAfterUnlock(L, lock, err.value());
    }

    lua_newtable(L);  // create table of the elements
    int currLinkNo = 0;

    // stack now has following:
    //  1 = type (string)
    // -1 = table of links (to be returned)

    for (const auto [e, page_nb, layer]: elements) {
        auto* l = static_cast<const Link*>(e);
        lua_pushinteger(L, ++currLinkNo);  // index for later (settable)
        lua_newtable(L);                   // create link table

        // stack now has following:
        //  1 = type (string)
        // -3 = table of links (to be returned)
        // -2 = index of the current link
        // -1 = current link table

        lua_pushstring(L, l->getText().c_str());
        lua_setfield(L, -2, "text");  // add text to link element

        lua_pushstring(L, l->getUrl().c_str());
        lua_setfield(L, -2, "url");  // add url to link element

        lua_pushinteger(L, l->getAlignment());
        lua_setfield(L, -2, "alignment");  // add alignment to link element

        lua_newtable(L);  // font table to stack
        auto font = l->getFont();
        lua_pushstring(L, font.getName().c_str());
        lua_setfield(L, -2, "name");  // add font to link
        lua_pushnumber(L, font.getSize());
        lua_setfield(L, -2, "size");  // add size to link
        lua_setfield(L, -2, "font");  // insert font-table to link element

        lua_pushinteger(L, as_signed(uint32_t(l->getColor()) & 0xffffffU));
        lua_setfield(L, -2, "color");  // add color to link

        auto [x, y] = l->getOrigin();
        lua_pushnumber(L, x);
        lua_setfield(L, -2, "x");  // add x coordindate to link

        lua_pushnumber(L, y);
        lua_setfield(L, -2, "y");  // add y coordinate to link

        const auto& box = l->getBoundingBox();
        lua_pushnumber(L, box.width);
        lua_setfield(L, -2, "width");  // add width to link

        lua_pushnumber(L, box.height);
        lua_setfield(L, -2, "height");  // add height to link

        lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(l)));
        lua_setfield(L, -2, "ref");

        if (layer.has_value()) {
            lua_pushinteger(L, as_signed(layer.value()));
            lua_setfield(L, -2, "layer");  // add layer to link
        }

        if (page_nb.has_value()) {
            lua_pushinteger(L, as_signed(page_nb.value()));
            lua_setfield(L, -2, "page");  // add page to link
        }

        lua_settable(L, -3);  // add link to elements
    }
    return 1;
}

/**
 * Puts a Lua Table of the Strokes (from the selection tool / selected layer / selected page / all document) onto the
 * stack. When called with "page" to retrieve all elements on the current page, it also adds a field "layer" for
 * the layer containing the element, and when called with "all" it additionally adds a field "page" containing its page
 * index together with its layer (all of them being indexed from 1).
 *
 * Is inverse to app.addStrokes
 *
 * @param type string "selection" or "layer" or "page" or "all"
 * @return {x:number[], y:number[], pressure:number[], tool:string, width:number, color:integer, fill:number,
 * linestyle:string, ref:lightuserdata, page:number|nil, layer:number|nil}[] strokes
 *
 * Required argument: type ("selection" or "layer" or "page" or "all")
 *
 * Example: local strokes = app.getStrokes("all")
 *
 * possible return value:
 * {
 *         {   -- Inside a stroke are three tables of equivalent length that represent a series of points
 *             ["x"]        = { [1] = 110.0, [2] = 120.0, [3] = 130.0, ... },
 *             ["y"]        = { [1] = 200.0, [2] = 205.0, [3] = 210.0, ... },
 *             -- pressure is only present if pressure is set -> pressure member might be nil
 *             ["pressure"] = { [1] = 0.8,   [2] = 0.9,   [3] = 1.1, ... },
 *             -- Each stroke has individually handled options
 *             ["tool"] = "pen",
 *             ["width"] = 3.8,
 *             ["color"] = 0xa000f0,
 *             ["fill"] = 0,
 *             ["lineStyle"] = "plain",
 *             ["ref"] = userdata: 0x5f644c02c538,
 *             ["page"] = 1, -- Only present when called with "all"
 *             ["layer"] = 1, -- Only present when called with "all" or "page"
 *         },
 *         {
 *             ["x"]         = {207, 207.5, 315.2, 315.29, 207.5844},
 *             ["y"]         = {108, 167.4, 167.4, 108.70, 108.7094},
 *             ["tool"]      = "pen",
 *             ["width"]     = 0.85,
 *             ["color"]     = 16744448,
 *             ["fill"]      = -1,
 *             ["lineStyle"] = "plain",
 *             ["ref"] = userdata: 0x5f644c02d440
 *             ["page"] = 2,
 *             ["layer"] = 1,
 *         },
 *         {
 *             ["x"]         = {387.60, 387.6042, 500.879, 500.87, 387.604},
 *             ["y"]         = {153.14, 215.8661, 215.866, 153.14, 153.148},
 *             ["tool"]      = "pen",
 *             ["width"]     = 0.85,
 *             ["color"]     = 16744448,
 *             ["fill"]      = -1,
 *             ["lineStyle"] = "plain",
 *             ["ref"] = userdata: 0x5f644c0700d0
 *             ["page"] = 2,
 *             ["layer"] = 2,
 *         },
 * }
 */
static int applib_getStrokes(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    std::string type = luaL_checkstring(L, 1);
    Control* control = plugin->getControl();

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TSTRING);

    auto lock = std::shared_lock(*control->getDocument());
    const auto& [err, elements] = getElementsFromHelper(control, type, ELEMENT_STROKE);
    if (err.has_value()) {
        return luaLErrorAfterUnlock(L, lock, err.value());
    }

    lua_newtable(L);  // create table of the elements
    int currStrokeNo = 0;
    int currPointNo = 0;

    // stack now has following:
    //  1 = type (string)
    // -1 = table of strokes (to be returned)

    for (const auto [e, page_nb, layer]: elements) {
        auto* s = static_cast<const Stroke*>(e);
        lua_pushinteger(L, ++currStrokeNo);  // index for later (settable)
        lua_newtable(L);                     // create stroke table

        // stack now has following:
        //  1 = type (string)
        // -3 = table of strokes (to be returned)
        // -2 = index of the current stroke
        // -1 = current stroke

        lua_newtable(L);  // create table of x-coordinates
        for (auto p: s->getPointVector()) {
            lua_pushinteger(L, ++currPointNo);  // key
            lua_pushnumber(L, p.x);             // value
            lua_settable(L, -3);                // insert
        }
        lua_setfield(L, -2, "x");  // add x-coordinates to stroke
        currPointNo = 0;

        lua_newtable(L);  // create table for y-coordinates
        for (auto p: s->getPointVector()) {
            lua_pushinteger(L, ++currPointNo);  // key
            lua_pushnumber(L, p.y);             // value
            lua_settable(L, -3);                // insert
        }
        lua_setfield(L, -2, "y");  // add y-coordinates to stroke
        currPointNo = 0;

        if (s->hasPressure()) {
            lua_newtable(L);  // create table for pressures
            for (auto p: s->getPointVector()) {
                lua_pushinteger(L, ++currPointNo);  // key
                lua_pushnumber(L, p.z);             // value
                lua_settable(L, -3);                // insert
            }
            lua_setfield(L, -2, "pressure");  // add pressures to stroke
            currPointNo = 0;
        }

        // stack now has following:
        //  1 = type (string)
        // -3 = table of strokes (to be returned)
        // -2 = index of the current stroke
        // -1 = current stroke

        StrokeTool tool = s->getToolType();
        if (tool == StrokeTool::PEN) {
            lua_pushstring(L, "pen");
        } else if (tool == StrokeTool::ERASER) {
            lua_pushstring(L, "eraser");
        } else if (tool == StrokeTool::HIGHLIGHTER) {
            lua_pushstring(L, "highlighter");
        } else {
            return luaLErrorAfterUnlock(L, lock, "Unknown StrokeTool::Value.");
        }
        lua_setfield(L, -2, "tool");  // add tool to stroke

        lua_pushnumber(L, s->getWidth());
        lua_setfield(L, -2, "width");  // add width to stroke

        lua_pushinteger(L, as_signed(uint32_t(s->getColor()) & 0xffffffU));
        lua_setfield(L, -2, "color");  // add color to stroke

        lua_pushinteger(L, s->getFill());
        lua_setfield(L, -2, "fill");  // add fill to stroke

        lua_pushstring(L, StrokeStyle::formatStyle(s->getLineStyle()).c_str());
        lua_setfield(L, -2, "lineStyle");  // add linestyle to stroke

        lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(s)));
        lua_setfield(L, -2, "ref");

        if (layer.has_value()) {
            lua_pushinteger(L, as_signed(layer.value()));
            lua_setfield(L, -2, "layer");  // add layer to text
        }

        if (page_nb.has_value()) {
            lua_pushinteger(L, as_signed(page_nb.value()));
            lua_setfield(L, -2, "page");  // add page to text
        }

        lua_settable(L, -3);  // add stroke to returned table
    }
    return 1;
}

/**
 * Notifies program of any updates to the working document caused
 * by the API.
 *
 * Example: app.refreshPage()
 */
static int applib_refreshPage(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    PageRef const& page = ctrl->getCurrentPage();
    if (page) {
        page->firePageChanged();
    } else {
        return luaL_error(L, "Called applib_refreshPage, but there is no current page.");
    }
    return 0;
}

/**
 * Change page background of current page
 *
 * @param background string backgroundType (e.g. "graph")
 *
 * Example: app.changeCurrentPageBackground("graph")
 * changes the page background of the current page to graph paper
 */
static int applib_changeCurrentPageBackground(lua_State* L) {
    PageType pt;
    pt.format = PageTypeHandler::getPageTypeFormatForString(luaL_checkstring(L, 1));
    pt.config = luaL_optstring(L, 2, "");

    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    PageBackgroundChangeController* pageBgCtrl = ctrl->getPageBackgroundChangeController();
    pageBgCtrl->changeCurrentPageBackground(pt);

    return 0;
}

/**
 * Query all colors of the current palette.
 *
 * @return {color: integer, name: string}[] options
 *
 * Example: palette = app.getColorPalette()
 * possible return value:
 * {
 *     [1] = {color = 0xffffff, name = "white" },
 *     [2] = {color = 0x000000, name = "black" },
 *     [3] = {color = 0xdc8a78, name = "Rosewater" },
 * }
 *
 */
static int applib_getColorPalette(lua_State* L) {
    // discard any extra arguments passed in
    lua_settop(L, 0);

    Plugin* plugin = Plugin::getPluginFromLua(L);
    const Palette& palette = plugin->getControl()->getPalette();


    lua_newtable(L);  // return table
    for (size_t i = 0; i < palette.size(); i++) {
        lua_pushinteger(L, as_signed(i) + 1);  // index in return table
        lua_newtable(L);                       // item table

        const auto& col = palette.getColorAt(i);
        lua_pushstring(L, col.getName().c_str());
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, as_signed(uint32_t(col.getColor()) & 0xffffffU));
        lua_setfield(L, -2, "color");

        lua_settable(L, -3);
    }
    return 1;
}

/**
 * Change color of a specified tool or of the current tool
 *
 * @param opts {color: integer, tool: string, selection: boolean} options (`selection=true` -> new color applies to
 * active selection as well, `tool=nil` (unset) -> currently active tool is being used)
 *
 * Example 1: app.changeToolColor({["color"] = 0xff00ff, ["tool"] = "PEN"})
 * changes the color of the pen tool to violet without applying this change to the current selection
 *
 * Example 2: app.changeToolColor({["color"] = 0xff0000, ["selection"] = true })
 * changes the color of the current tool to red and also applies it to the current selection if there is one
 */
static int applib_changeToolColor(lua_State* L) {

    // discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "selection"); /* either true or false, for changing selection color
                                       defaults to false*/
    lua_getfield(L, 1, "tool");      /* "pen", "highlighter", "text"
                                      "select_rect", "select_object", "select_region"
                                      if omitted, current Tool is used */
    lua_getfield(L, 1, "color");     // an RGB hex code defining the color
    // stack now has following:
    //    1 = {["color"] = 0xff00ff, ["tool"] = "PEN", ["selection"] = true}
    //   -3 = true
    //   -2 = "pen"
    //   -1 = 0xff0077

    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* ctrl = plugin->getControl();
    ToolHandler* toolHandler = ctrl->getToolHandler();

    bool selection = false;
    if (lua_isboolean(L, -3)) {
        selection = lua_toboolean(L, -3);
    } else if (!lua_isnil(L, -3)) {
        return luaL_error(L, ""
                             "selection"
                             " key should be a boolean value (or nil)");
    }

    ToolType toolType = toolHandler->getToolType();
    const char* toolStr = luaL_optstring(L, -2, nullptr);
    if (toolStr != nullptr) {
        toolType = toolTypeFromString(toolStr);
        if (toolType == TOOL_NONE) {  // for backwards compatibility
            toolType = toolTypeFromString(StringUtils::toLowerCase(toolStr));
        }
    }

    if (toolType == TOOL_NONE) {
        lua_pop(L, 3);
        return luaL_error(L, "tool \"%s\" is not valid or no tool has been selected",
                          toolTypeToString(toolType).data());
    }

    uint32_t color = 0x000000;
    if (lua_isinteger(L, -1)) {
        color = static_cast<uint32_t>(as_unsigned(lua_tointeger(L, -1)));
        if (color > 0xffffff) {
            std::stringstream msg;
            msg << "Color 0x" << std::hex << color << " is too large. Use 0xRRGGBB format.";
            return luaL_error(L, msg.str().c_str());  // luaL_error does not support %x for hex numbers
        }
    } else if (!lua_isnil(L, -1)) {
        return luaL_error(L, " "
                             "color"
                             " key should be an RGB hex code in the form 0xRRGGBB (or nil)");
    }

    Tool& tool = toolHandler->getTool(toolType);

    if (tool.hasCapability(TOOL_CAP_COLOR)) {
        uint8_t currentAlpha = tool.getColor().alpha;
        Color newColor = Color(color | (static_cast<uint32_t>(currentAlpha) << 24));
        tool.setColor(newColor);
        ctrl->toolColorChanged();
        if (selection) {
            ctrl->changeColorOfSelection();
        }
    } else {
        return luaL_error(L, "tool \"%s\" has no color capability", toolTypeToString(toolType).data());
    }

    return 0;
}

/**
 * Select Background Pdf Page for Current Page
 * First argument is an integer (page number) and the second argument is a boolean (isRelative)
 * specifying whether the page number is relative to the current pdf page or absolute
 *
 * @param pageNr integer page-nunmber
 * @param relative boolean should `pageNr` be interpreted relative?
 *
 * Example 1: app.changeBackgroundPdfPageNr(1, true)
 * changes the pdf page to the next one (relative mode)
 *
 * Example 2: app.changeBackgroundPdfPageNr(7, false)
 * changes the page background to the 7th pdf page (absolute mode)
 */
static int applib_changeBackgroundPdfPageNr(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);

    size_t nr = as_unsigned(luaL_checkinteger(L, 1));
    bool relative = true;
    if (lua_isboolean(L, 2)) {
        relative = lua_toboolean(L, 2);
    }

    Control* control = plugin->getControl();
    Document* doc = control->getDocument();
    PageRef const& page = control->getCurrentPage();

    if (!page) {
        return luaL_error(L, "No page!");
    }

    size_t selected = nr - 1;
    if (relative) {
        bool isPdf = page->getBackgroundType().isPdfPage();
        if (isPdf) {
            selected = page->getPdfPageNr() + nr;
        } else {
            return luaL_error(L, "Current page has no pdf background, cannot use relative mode!");
        }
    }
    if (selected < doc->getPdfPageCount()) {
        std::lock_guard lock(*doc);

        // no need to set a type, if we set the page number the type is also set
        page->setBackgroundPdfPageNr(selected);

        XojPdfPageSPtr p = doc->getPdfPage(selected);
        page->setSize(p->getWidth(), p->getHeight());
    } else {
        return luaL_error(L, "Pdf page number %d does not exist!", selected + 1);
    }

    return 0;
}

/*
 * pushes an rectangle (width, height, x, y) to the lua stack as a new table
 * in most cases you'll want to do a
 * lua_newtable(L);  // create rectangle table
 * before and a
 * lua_setfield(L, -2, "rectangleTable");  // add rectangle table to other table
 * after this function
 */
static void pushRectangleHelper(lua_State* L, xoj::util::Rectangle<double> rect) {
    lua_pushnumber(L, rect.width);
    lua_setfield(L, -2, "width");
    lua_pushnumber(L, rect.height);
    lua_setfield(L, -2, "height");
    lua_pushnumber(L, rect.x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, rect.y);
    lua_setfield(L, -2, "y");
}

/**
 * Returns a table encoding all info on the chosen tool (active, pen, highlighter, eraser or text) in a Lua table.
 *
 * @param tool string tool to get the information for
 * @return {} info varies a lot depending on the tool
 *
 * The Lua table will be of one of the following shapes
 *
 * for pen:
 * {
 *   "size" = string
 *   "color" = integer
 *   "filled" = bool
 *   "fillOpacity" = integer (0 to 255)
 *   "drawingType" = string
 *   "lineStyle" = string
 * }
 *
 * See /src/control/ToolEnums.cpp for possible values of "size".
 *
 * for text:
 * {
 *   "font" = {
 *     name = string.
 *     size = number
 *   }
 *   "color" = integer
 * }
 *
 * for active tool:
 * {
 *   "type" = string
 *   "size" = {
 *     name = string.
 *     value = number
 *   }
 *   "color" = integer
 *   "fillOpacity" = integer (0 to 255)
 *   "drawingType" = string
 *   "lineStyle" = string
 *   "thickness" = number
 * }
 *
 * See /src/control/ToolEnums.cpp for possible values of "type", "size", "drawingType" and "lineStyle".
 *
 * for eraser:
 * {
 *   "type" = string
 *   "size" = string
 * }
 *
 * See /src/control/ToolEnums.cpp for possible values of "type" and "size".
 *
 * for highlighter:
 * {
 *   "size" = string
 *   "color" = integer
 *   "filled" = bool
 *   "fillOpacity" = integer (0 to 255)
 *   "drawingType" = string
 * }
 *
 * See /src/control/ToolEnums.cpp for possible values of "size".
 *
 * for selection:
 * {
 *   -- bounding box as drawn in the UI (includes padding on all sides)
 *   "boundingBox" = {
 *      "width"  = number
 *      "height" = number
 *      "x"      = number
 *      "y"      = number
 *   }
 *   -- same as "boundingBox" but the state before any transformation was applied
 *   "originalBounds" = {
 *      "width"  = number
 *      "height" = number
 *      "x"      = number
 *      "y"      = number
 *   }
 *   -- bounds used for snapping (doesn't include padding and doesn't account to line width)
 *   -- for more information see https://github.com/xournalpp/xournalpp/pull/4359#issuecomment-1304395011
 *   "snappedBounds" = {
 *      "width"  = number
 *      "height" = number
 *      "x"      = number
 *      "y"      = number
 *   }
 *   "rotation" = number
 * }
 *
 * Example 1: local penInfo = app.getToolInfo("pen")
 *            local size = penInfo["size"]
 *            local opacity = penInfo["fillOpacity"]
 * *
 * Example 2: local font = app.getToolInfo("text")["font"]
 *            local fontname = font["name"]
 *            local fontsize = font["size"]
 *
 * Example 3: local color = app.getToolInfo("text")["color"]
 *            local red = color >> 16 & 0xff
 *            local green = color >> 8 & 0xff
 *            local blue = color & 0xff
 *
 * Example 4: local activeToolInfo = app.getToolInfo("active")
 *            local thickness = activeToolInfo["thickness"]
 *            local drawingType = activeToolInfo["drawingType"]
 *
 * Example 5: local eraserInfo = app.getToolInfo("eraser")
 *            local type = eraserInfo["type"]
 *            local size = eraserInfo["size"]
 *            local sizeName = size["name"]
 *            local thickness = size["value"]
 *
 * Example 6: local highlighterInfo = app.getToolInfo("highlighter")
 *            local sizeName = highlighterInfo["size"]["name"]
 *            local opacity = highlighterInfo["fillOpacity"]
 *
 * Example 7: local selectionInfo = app.getToolInfo("selection")
 *            local rotation = selectionInfo["rotation"]
 *            local boundingX = selectionInfo["boundingBox"]["x"]
 *            local snappedBoundsWidth = selectionInfo["snappedBounds"]["width"]
 */
static int applib_getToolInfo(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    ToolHandler* toolHandler = control->getToolHandler();

    // discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TSTRING);

    const char* mode = luaL_checkstring(L, -1);
    lua_newtable(L);  // return table

    // stack now has following:
    //    1 = mode
    //   -1 = table to be returned

    if (strcmp(mode, "active") == 0) {
        auto toolType = toolTypeToString(toolHandler->getToolType());

        auto toolSize = toolSizeToString(toolHandler->getSize());
        double thickness = toolHandler->getThickness();

        Color color = toolHandler->getColor();
        int fillOpacity = toolHandler->getFill();
        auto drawingType = drawingTypeToString(toolHandler->getDrawingType());
        auto lineStyle = StrokeStyle::formatStyle(toolHandler->getLineStyle());


        lua_pushstring(L, toolType.data());  // value
        lua_setfield(L, -2, "type");         // insert

        lua_newtable(L);  // beginning of "size" table

        lua_pushstring(L, toolSize.data());  // value
        lua_setfield(L, -2, "name");         // insert

        lua_pushnumber(L, thickness);  // value
        lua_setfield(L, -2, "value");  // insert

        lua_setfield(L, -2, "size");  // end of "size" table

        lua_pushinteger(L, as_signed(uint32_t(color) & 0xffffffU));  // value
        lua_setfield(L, -2, "color");                                // insert

        lua_pushinteger(L, fillOpacity);     // value
        lua_setfield(L, -2, "fillOpacity");  // insert

        lua_pushstring(L, drawingType.data());  // value
        lua_setfield(L, -2, "drawingType");     // insert

        lua_pushstring(L, lineStyle.data());  // value
        lua_setfield(L, -2, "lineStyle");     // insert
    } else if (strcmp(mode, "pen") == 0) {
        auto size = toolSizeToString(toolHandler->getPenSize());
        double thickness = toolHandler->getToolThickness(TOOL_PEN)[toolSizeFromString(size.data())];

        int fillOpacity = toolHandler->getPenFill();
        bool filled = toolHandler->getPenFillEnabled();

        Tool& tool = toolHandler->getTool(TOOL_PEN);
        Color color = tool.getColor();
        auto drawingType = drawingTypeToString(tool.getDrawingType());
        std::string lineStyle = StrokeStyle::formatStyle(tool.getLineStyle());

        lua_newtable(L);  // beginning of "size" table

        lua_pushstring(L, size.data());  // value
        lua_setfield(L, -2, "name");     // insert

        lua_pushnumber(L, thickness);  // value
        lua_setfield(L, -2, "value");  // insert

        lua_setfield(L, -2, "size");  // end of "size" table

        lua_pushinteger(L, as_signed(uint32_t(color) & 0xffffffU));  // value
        lua_setfield(L, -2, "color");                                // insert

        lua_pushstring(L, drawingType.data());  // value
        lua_setfield(L, -2, "drawingType");     // insert

        lua_pushstring(L, lineStyle.c_str());  // value
        lua_setfield(L, -2, "lineStyle");      // insert

        lua_pushboolean(L, filled);     // value
        lua_setfield(L, -2, "filled");  // insert

        lua_pushinteger(L, fillOpacity);     // value
        lua_setfield(L, -2, "fillOpacity");  // insert
    } else if (strcmp(mode, "highlighter") == 0) {
        auto size = toolSizeToString(toolHandler->getHighlighterSize());
        double thickness = toolHandler->getToolThickness(TOOL_HIGHLIGHTER)[toolSizeFromString(size.data())];

        int fillOpacity = toolHandler->getHighlighterFill();
        bool filled = toolHandler->getHighlighterFillEnabled();

        Tool& tool = toolHandler->getTool(TOOL_HIGHLIGHTER);
        Color color = tool.getColor();
        auto drawingType = drawingTypeToString(tool.getDrawingType());

        lua_newtable(L);  // beginning of "size" table

        lua_pushstring(L, size.data());  // value
        lua_setfield(L, -2, "name");     // insert

        lua_pushnumber(L, thickness);  // value
        lua_setfield(L, -2, "value");  // insert

        lua_setfield(L, -2, "size");  // end of "size" table

        lua_pushinteger(L, as_signed(uint32_t(color) & 0xffffffU));  // value
        lua_setfield(L, -2, "color");                                // insert

        lua_pushstring(L, drawingType.data());  // value
        lua_setfield(L, -2, "drawingType");     // insert

        lua_pushboolean(L, filled);     // value
        lua_setfield(L, -2, "filled");  // insert

        lua_pushinteger(L, fillOpacity);     // value
        lua_setfield(L, -2, "fillOpacity");  // insert
    } else if (strcmp(mode, "eraser") == 0) {
        auto type = eraserTypeToString(toolHandler->getEraserType());

        auto size = toolSizeToString(toolHandler->getEraserSize());
        double thickness = toolHandler->getToolThickness(ToolType::TOOL_ERASER)[toolSizeFromString(size.data())];

        lua_pushstring(L, type.data());  // value
        lua_setfield(L, -2, "type");     // insert

        lua_newtable(L);  // beginning of "size" table

        lua_pushstring(L, size.data());  // value
        lua_setfield(L, -2, "name");     // insert

        lua_pushnumber(L, thickness);  // value
        lua_setfield(L, -2, "value");  // insert

        lua_setfield(L, -2, "size");  // end of "size" table
    } else if (strcmp(mode, "text") == 0) {
        Settings* settings = control->getSettings();
        XojFont& font = settings->getFont();
        std::string fontname = font.getName();
        double size = font.getSize();

        Tool& tool = toolHandler->getTool(TOOL_TEXT);
        Color color = tool.getColor();

        lua_newtable(L);  // font table

        lua_pushstring(L, fontname.c_str());  // value
        lua_setfield(L, -2, "name");          // insert

        lua_pushnumber(L, size);      // value
        lua_setfield(L, -2, "size");  // insert

        lua_setfield(L, -2, "font");  // insert font table

        lua_pushinteger(L, as_signed(uint32_t(color) & 0xffffffU));  // value
        lua_setfield(L, -2, "color");                                // insert
        // results in {font={name="fontname", size=0}, color=0x0}
    } else if (strcmp(mode, "selection") == 0) {
        auto sel = control->getWindow()->getXournal()->getSelection();
        if (!sel) {
            return luaL_error(L, "There is no selection! ");
        }
        auto rect = sel->getRect();

        lua_pushnumber(L, sel->getRotation());
        lua_setfield(L, -2, "rotation");

        lua_newtable(L);  // create originalBounds table
        pushRectangleHelper(L, sel->getOriginalBounds());
        lua_setfield(L, -2, "originalBounds");  // add originalBounds table to return table

        lua_newtable(L);  // create snappedBounds table
        pushRectangleHelper(L, sel->getSnappedBounds());
        lua_setfield(L, -2, "snappedBounds");  // add snappedBounds table to return table

        lua_newtable(L);  // create boundingBox table
        pushRectangleHelper(L, rect);
        lua_setfield(L, -2, "boundingBox");  // add boundingBox table to return table
    }
    return 1;
}

/**
 * Returns a table encoding the document structure in a Lua table.
 *
 * @return {pages:{pageWidth:number, pageHeight:number, isAnnotated:boolean, pageTypeFormat:string,
 * pageTypeConfig:string, backgroundColor:integer, pdfBackgroundPageNo:integer, layers:{isVisible:boolean,
 * isAnnotated:boolean}[], currentLayer:integer}[], currentPage:integer, pdfBackgroundFilename:string,
 * xoppFilename:string}
 *
 * The shape of the returned Lua table will be:
 * {
 *   "pages" = {
 *     {
 *       "pageWidth" = number,
 *       "pageHeight" = number,
 *       "isAnnotated" = bool,
 *       "pageTypeFormat" = string,
 *       "pageTypeConfig" = string,
 *       "backgroundColor" = integer,
 *       "pdfBackgroundPageNo" = integer (0, if there is no pdf background page),
 *       "layers" = {
 *         [0] = {
 *           "isVisible" = bool
 *         },
 *         [1] = {
 *           "isVisible" = bool,
 *           "isAnnotated" = bool
 *         },
 *         ...
 *       },
 *       "currentLayer" = integer
 *     },
 *     ...
 *   }
 *   "currentPage" = integer,
 *   "pdfBackgroundFilename" = string (empty if there is none)
 *   "xoppFilename" = string (empty if there is none)
 * }
 *
 * Example: local docStructure = app.getDocumentStructure()
 */
static int applib_getDocumentStructure(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Document* doc = control->getDocument();

    lua_newtable(L);

    lua_pushliteral(L, "pages");
    lua_newtable(L);  // beginning of pages table

    // stack now has following:
    //   -2 = table to be returned
    //   -1 = pages table/array

    // add pages
    for (size_t p = 1; p <= doc->getPageCount(); ++p) {
        auto page = doc->getPage(p - 1);
        lua_pushinteger(L, as_signed(p));  // key of the page
        lua_newtable(L);                   // beginning of table for page p

        lua_pushnumber(L, page->getWidth());  // value
        lua_setfield(L, -2, "pageWidth");     // insert

        lua_pushnumber(L, page->getHeight());  // value
        lua_setfield(L, -2, "pageHeight");     // insert

        lua_pushboolean(L, page->isAnnotated());  // value
        lua_setfield(L, -2, "isAnnotated");       // insert

        PageType pt = page->getBackgroundType();
        std::string pageTypeFormat = PageTypeHandler::getStringForPageTypeFormat(pt.format);
        lua_pushstring(L, pageTypeFormat.c_str());  // value
        lua_setfield(L, -2, "pageTypeFormat");      // insert

        lua_pushstring(L, pt.config.c_str());   // value
        lua_setfield(L, -2, "pageTypeConfig");  // insert

        lua_pushinteger(L, as_signed(uint32_t(page->getBackgroundColor()) & 0xffffffU));  // value
        lua_setfield(L, -2, "backgroundColor");                                           // insert

        lua_pushinteger(L, as_signed(page->getPdfPageNr()) + 1);  // value
        lua_setfield(L, -2, "pdfBackgroundPageNo");               // insert

        lua_newtable(L);  // beginning of layers table

        // add background layer
        lua_pushinteger(L, 0);  // key of the layer
        lua_newtable(L);        // beginning of table for background layer

        lua_pushboolean(L, page->isLayerVisible(0U));  // value
        lua_setfield(L, -2, "isVisible");              // insert

        lua_pushstring(L, page->getBackgroundName().c_str());  // value
        lua_setfield(L, -2, "name");                           // insert

        lua_settable(L, -3);  // end of table for background layer

        // add (non-background) layers
        int currLayer = 0;

        for (auto l: page->getLayers()) {
            lua_pushinteger(L, ++currLayer);  // key of the layer
            lua_newtable(L);                  // beginning of table for layer l

            lua_pushstring(L, l->getName().c_str());  // value
            lua_setfield(L, -2, "name");              // insert

            lua_pushboolean(L, l->isVisible());  // value
            lua_setfield(L, -2, "isVisible");    // insert

            lua_pushboolean(L, l->isAnnotated());  // value
            lua_setfield(L, -2, "isAnnotated");    // insert

            lua_settable(L, -3);  // end of table for layer l
        }
        lua_setfield(L, -2, "layers");  // end of layers table

        lua_pushinteger(L, as_signed(page->getSelectedLayerId()));  // value
        lua_setfield(L, -2, "currentLayer");                        // insert

        lua_settable(L, -3);  // end of table for page p
    }
    lua_settable(L, -3);  // end of pages table

    lua_pushinteger(L, as_signed(control->getCurrentPageNo()) + 1);  // value
    lua_setfield(L, -2, "currentPage");                              // insert

    lua_pushstring(L, doc->getPdfFilepath().string().c_str());  // value
    lua_setfield(L, -2, "pdfBackgroundFilename");               // insert

    lua_pushstring(L, doc->getFilepath().string().c_str());  // value
    lua_setfield(L, -2, "xoppFilename");                     // insert

    return 1;
}

/**
 * Scrolls to the page specified relatively or absolutely (by default)
 * The page number is clamped to the range between the first and last page
 *
 * @param page integer (automatically clamped)
 * @param relative boolean
 *
 * Example 1: app.scrollToPage(1, true)
 * scrolls to the next page (relative mode)
 *
 * Example 2: app.scrollToPage(10)
 * scrolls to page 10 (absolute mode)
 **/
static int applib_scrollToPage(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();

    int val = static_cast<int>(luaL_checkinteger(L, 1));
    bool relative = false;
    if (lua_isboolean(L, 2)) {
        relative = lua_toboolean(L, 2);
    }
    int page = (relative) ? static_cast<int>(control->getCurrentPageNo()) + val : val - 1;

    const int first = 0;
    const int last = static_cast<int>(control->getDocument()->getPageCount()) - 1;
    control->getScrollHandler()->scrollToPage(static_cast<size_t>(std::clamp(page, first, last)));

    return 0;
}

/**
 * Scrolls to the position relatively (by default) or absolutely (whole layout)
 *
 * @param x number
 * @param y number
 * @param relative boolean
 *
 * Example 1: app.scrollToPos(20,10)
 * scrolls 20 pixel right and 10 pixel down from current position (relative mode)
 *
 * Example 2: app.scrollToPos(200, 50, false)
 * scrolls to absolute pixel coordinates (200, 50) from top left corner of the layout (absolute mode)
 **/
static int applib_scrollToPos(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Layout* layout = control->getWindow()->getLayout();

    double dx = luaL_checknumber(L, 1);
    double dy = luaL_checknumber(L, 2);
    bool relative = true;
    if (lua_isboolean(L, 3)) {
        relative = lua_toboolean(L, 3);
    }

    if (relative) {
        layout->scrollRelative(dx, dy);
    } else {
        layout->scrollAbs(dx, dy);
    }

    return 0;
}

/**
 * Obtains the current absolute scroll position (position on the whole layout) and width and height of the currently
 * visible window, measured in pixels.
 *
 * @return {x:number, y:number, width:number, height:number}
 *
 * Example: local scrollPos = app.getScrollPos()
 *
 * return value:
 * {
 *     ["x"] = number,
 *     ["y"] = number,
 *     ["width"] = number,
 *     ["height"] = number,
 * }
 **/
static int applib_getScrollPos(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    auto rect = control->getWindow()->getLayout()->getVisibleRect();

    // create table for current image
    lua_newtable(L);

    // "x": number
    lua_pushnumber(L, rect.x);
    lua_setfield(L, -2, "x");

    // "y": number
    lua_pushnumber(L, rect.y);
    lua_setfield(L, -2, "y");

    // "width": number
    lua_pushnumber(L, rect.width);
    lua_setfield(L, -2, "width");

    // "height": number
    lua_pushnumber(L, rect.height);
    lua_setfield(L, -2, "height");
    return 1;
}

/**
 * Obtains the label of the specified page in the pdf background.
 *
 * @param page integer
 * @return string|nil Returns the label on success and (nil, message) if page number is out of range.
 * @return string
 *
 * Example 1: local label = app.getPageLabel(10)
 ' obtains the page label of page 10 in the background pdf
 **/
static int applib_getPageLabel(lua_State* L) {
    const Plugin* plugin = Plugin::getPluginFromLua(L);
    const Control* control = plugin->getControl();
    const XojPdfDocument& doc = control->getDocument()->getPdfDocument();

    const size_t pagenr = static_cast<size_t>(luaL_checkinteger(L, 1)) - 1;

    if (pagenr >= doc.getPageCount()) {
        lua_pushnil(L);
        lua_pushfstring(L, "page nr %zu is out of range", pagenr);
        return 2;
    }

    std::string label = doc.getPage(pagenr)->getPageLabel();
    lua_pushlstring(L, label.c_str(), label.length());
    return 1;
}

/**
 * Sets the current page as indicated (without scrolling)
 * The page number passed is clamped to the range between first page and last page
 *
 * @param pageNr integer (automatically clamped)
 *
 * Example: app.setCurrentPage(1)
 * makes the first page the new current page
 **/
static int applib_setCurrentPage(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    size_t pageId = as_unsigned(luaL_checkinteger(L, 1));
    const size_t first = 1;
    const size_t last = control->getDocument()->getPageCount();
    control->firePageSelected(std::clamp(pageId, first, last) - 1);

    return 0;
}

/**
 * Sets the width and height of the current page in pt = 1/72 inch either relatively or absolutely (by default)
 *
 * @param width number
 * @param height number
 * @param relative boolean
 *
 * Example 1: app.setPageSize(595.275591, 841.889764)
 * makes the current page have standard (A4 paper) width and height (absolute mode)
 *
 * Example 2: app.setPageSize(0, 14.17*6, true)
 * adds 14.17*6 pt = 3cm to the height of the page (relative mode)
 **/
static int applib_setPageSize(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Document* doc = control->getDocument();
    PageRef const& page = control->getCurrentPage();

    if (!page) {
        return luaL_error(L, "No page!");
    }

    double width = luaL_checknumber(L, 1);
    double height = luaL_checknumber(L, 2);

    bool relative = false;
    if (lua_isboolean(L, 3)) {
        relative = lua_toboolean(L, 3);
    }

    if (relative) {
        width += page->getWidth();
        height += page->getHeight();
    }

    if (width > 0 && height > 0) {
        doc->lock();
        double oldW = page->getWidth();
        double oldH = page->getHeight();
        Document::setPageSize(page, width, height);
        doc->unlock();
        control->getUndoRedoHandler()->addUndoAction(std::make_unique<PageSizeChangeUndoAction>(page, oldW, oldH));
    }

    size_t pageNo = doc->indexOf(page);
    if (pageNo != npos && pageNo < doc->getPageCount()) {
        control->firePageSizeChanged(pageNo);
    }

    return 0;
}

/**
 * Sets the current layer of the current page as indicated and updates visibility if specified (by default it does not)
 * Displays an error message, if the selected layer does not exist
 *
 * @param layerNr integer number of the (non-background) layer
 * @param change_visibility boolean true -> makes all layers up to the selected one visible, all others invisible
 *
 * Example 1: app.setCurrentLayer(2, true)
 * makes the second (non-background) layer the current layer and makes layers 1, 2 and the background layer visible, the
 *others hidden
 *
 * Example 2: app.setCurrentLayer(2, false)
 * makes the second (non-background) layer the current layer and does not change visibility
 **/
static int applib_setCurrentLayer(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef const& page = control->getCurrentPage();

    if (!page) {
        return luaL_error(L, "No page!");
    }

    size_t layerCount = page->getLayerCount();
    size_t layerId = as_unsigned(luaL_checkinteger(L, 1));

    if (layerId > layerCount) {
        return luaL_error(L, "No layer with layer ID %d", layerId);
    }

    bool update = false;
    if (lua_isboolean(L, 2)) {
        update = lua_toboolean(L, 2);
    }

    control->getLayerController()->switchToLay(layerId, update);

    return 0;
}

/**
 * Sets the visibility of the current layer
 *
 * @param visible boolean
 *
 * Example: app.setLayerVisibility(true)
 * makes the current layer visible
 */
static int applib_setLayerVisibility(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();

    bool enabled = true;
    if (lua_isboolean(L, 1)) {
        enabled = lua_toboolean(L, 1);
    }

    auto layerId = control->getCurrentPage()->getSelectedLayerId();
    control->getLayerController()->setLayerVisible(layerId, enabled);
    return 0;
}

/**
 * Sets currently selected layer's name.
 *
 * @param name string
 *
 * Example: app.setCurrentLayerName("Custom name 1")
 * Changes current layer name to "Custom name 1"
 **/
static int applib_setCurrentLayerName(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();

    if (lua_isstring(L, 1)) {
        auto name = lua_tostring(L, 1);
        control->getLayerController()->setCurrentLayerName(name);
    }

    return 0;
}

/**
 * Sets background name.
 *
 * @param name string
 *
 * Example: app.setBackgroundName("Custom name 1")
 * Changes background name to "Custom name 1"
 **/
static int applib_setBackgroundName(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef const& page = control->getCurrentPage();

    if (!page) {
        return luaL_error(L, "No page!");
    }

    if (lua_isstring(L, 1)) {
        auto name = lua_tostring(L, 1);
        std::lock_guard lock(*control->getDocument());
        page->setBackgroundName(name);
    }

    return 0;
}


/**
 * Gets the display DPI.
 *
 * @return integer displayDpi dpi of the display
 *
 * Example: app.getDisplayDpi()
 **/
static int applib_getDisplayDpi(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    int dpi = round_cast<int>(control->getZoomControl()->getZoom100Value() * Util::DPI_NORMALIZATION_FACTOR);
    lua_pushinteger(L, dpi);

    return 1;
}


/**
 * Gets the current zoom.
 *
 * @return double current zoom level
 *
 * Example: app.getZoom()
 **/
static int applib_getZoom(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    double zoom = control->getZoomControl()->getZoomReal();
    lua_pushnumber(L, zoom);

    return 1;
}


/**
 * Sets the current zoom.
 *
 * @param zoom number
 *
 * Example: app.setZoom(2.5)
 * Changes zoom level to 2.5
 **/
static int applib_setZoom(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    ZoomControl* zoomControl = control->getZoomControl();

    double newZoom = luaL_checknumber(L, 1) * zoomControl->getZoom100Value();
    zoomControl->setZoomFitMode(false);
    zoomControl->startZoomSequence();
    zoomControl->zoomSequenceChange(newZoom, false);
    zoomControl->endZoomSequence();

    return 0;
}


/**
 * Exports the current document as a pdf or as a svg or png image
 *
 * @param opts {outputFile:string, range:string, background:string, progressiveMode: boolean, backend: string}
 *
 * Example 1:
 * app.export({["outputFile"] = "Test.pdf", ["range"] = "2-5; 7", ["background"] = "none", ["progressiveMode"] = true})
 * uses progressiveMode, so for each page of the document, instead of rendering one PDF page, the page layers are
 * rendered one by one to produce as many pages as there are layers.
 *
 * Example 2:
 * app.export({["outputFile"] = "Test.svg", ["range"] = "3-", ["background"] = "unruled"})
 *
 * Example 3:
 * app.export({["outputFile"] = "Test.png", ["layerRange"] = "1-2", ["background"] = "all", ["pngWidth"] = 800})
 *
 * Example 4:
 * app.export({["outputFile"] = "Test.pdf", ["backend"] = "cairo"})
 * uses the cairo backend for the PDF export, which has a proper support for cropped pages.
 **/
static int applib_export(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Document* doc = control->getDocument();

    // discard any extra arguments passed in
    lua_settop(L, 1);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_getfield(L, 1, "backend");
    lua_getfield(L, 1, "outputFile");
    lua_getfield(L, 1, "range");
    lua_getfield(L, 1, "layerRange");
    lua_getfield(L, 1, "background");
    lua_getfield(L, 1, "progressiveMode");
    lua_getfield(L, 1, "pngDpi");
    lua_getfield(L, 1, "pngWidth");
    lua_getfield(L, 1, "dpiHeight");

    // stack now has following:
    //    1 = param table
    //   -9 = backend
    //   -8 = outputFile
    //   -7 = range
    //   -6 = layerRange
    //   -5 = background
    //   -4 = progressiveMode
    //   -3 = pngDpi
    //   -2 = pngWidth
    //   -1 = dpiHeight

    const char* outputFile = luaL_optstring(L, -8, nullptr);
    const char* range = luaL_optstring(L, -7, nullptr);
    const char* layerRange = luaL_optstring(L, -6, nullptr);
    const char* background = luaL_optstring(L, -5, "all");
    const char* backend = luaL_optstring(L, -9, "default");
    bool progressiveMode = lua_toboolean(L, -4);  // true unless nil or false
    int pngDpi = static_cast<int>(luaL_optinteger(L, -3, -1));
    int pngWidth = static_cast<int>(luaL_optinteger(L, -2, -1));
    int pngHeight = static_cast<int>(luaL_optinteger(L, -1, -1));

    ExportBackgroundType bgType = EXPORT_BACKGROUND_ALL;
    if (strcmp(background, "unruled") == 0) {
        bgType = EXPORT_BACKGROUND_UNRULED;
    } else if (strcmp(background, "none") == 0) {
        bgType = EXPORT_BACKGROUND_NONE;
    }


    /* "backend" selects the PDF export backend ("qpdf" or "cairo").
         The Cairo backend correctly handles cropped PDF pages where the crop box
         origin differs from the media box, avoiding text shifting on export (#7316).
         Defaults to "qpdf" for backwards compatibility. */

    PdfExportBackend backendType = PdfExportBackend::DEFAULT;
    backendType = PdfExportBackend::fromString(backend);

    if (outputFile == nullptr) {
        return luaL_error(L, "Missing output file!");
    }

    fs::path file = fs::path(outputFile);
    auto extension = file.extension();

    try {
        if (extension == ".pdf") {
            ExportHelper::exportPdf(doc, outputFile, range, layerRange, bgType, progressiveMode, backendType);
        } else if (extension == ".svg" || extension == ".png") {
            ExportHelper::exportImg(doc, outputFile, range, layerRange, pngDpi, pngWidth, pngHeight, bgType);
        }
    } catch (const std::exception& e) {
        return luaL_error(L, "Error exporting document: %s", e.what());
    }

    return 0;
}


/**
 * Opens a file and by default asks the user what to do with the old document.
 * Returns true when successful, false otherwise.
 *
 * @param path string
 * @param pageNr integer scroll to this page (defaults to 1)
 * @param oldDocument boolean don't ask weather to save the old document? (defaults to false)
 * @return boolean success
 *
 * Example 1: local success = app.openFile("home/username/bg.pdf")
 *            asks what to do with the old document and loads the file afterwards, scrolls to top
 *
 * Example 2: local sucess = app.openFile("home/username/paintings.xopp", 3, true)
 *            opens the file, scrolls to the 3rd page and does not ask to save the old document
 */
static int applib_openFile(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();

    const char* filename = luaL_checkstring(L, 1);

    int scrollToPage = 0;  // by default scroll to the same page like last time
    if (lua_isinteger(L, 2)) {
        scrollToPage = static_cast<int>(lua_tointeger(L, 2));
    }

    bool forceOpen = false;  // by default asks the user
    if (lua_isboolean(L, 3)) {
        forceOpen = lua_toboolean(L, 3);
    }

    control->openFile(fs::path(filename), [](bool) {}, scrollToPage - 1, forceOpen);
    lua_pushboolean(L, true);  // Todo replace with callback
    return 1;
}

/**
 * Adds images from the provided paths or the provided image data on the current page on the current layer.
 *
 * @param opts {images:{path:string, data:string, x:number, y:number, maxHeight:number, maxWidth:number,
 * aspectRatio:boolean}[], allowUndoRedoAction:string}
 * @return lightuserdata|string[]
 *
 * Global parameters:
 *  - images table: array of image-parameter-tables
 *  - allowUndoRedoAction string: Decides how the change gets introduced into the undoRedo action list "individual",
 *    "grouped" or "none"
 *
 * Parameters per image:
 *  - path string: filepath to the image
 *    or
 * - data string: (file) content of the image (exactly one of path and data should be specified)
 *  - x number: x-Coordinate where to place the left upper corner of the image (default: 0)
 *  - y number: y-Coordinate where to place the left upper corner of the image (default: 0)
 *  scaling options:
 *  - maxWidth integer: sets the width of the image in pixels. If that is too large for the page the image gets scaled
 *    down keeping the aspect-ratio provided by maxWidth/maxHeight (default: -1)
 *  - maxHeight integer: sets the height of the image in pixels. If that is too large for the page the image gets scaled
 *    down keeping the aspect-ratio provided by maxWidth/maxHeight (default: -1)
 *  - aspectRatio boolean: should the image be scaled in the other dimension to preserve the aspect ratio? Is only set
 *    to false if the parameter is false, nil leads to the default value of true (default: true)
 *  - scale number: factor to apply to the both dimensions in the end after setting width/height (with/without
 *    keeping aspect ratio) (default: 1)
 *
 * Note about scaling:
 * If the maxHeight-, the maxWidth- as well as the aspectRatio-parameter are given, the image will fit into the
 * rectangle specified with maxHeight/maxWidth. To preserve the aspect ratio, one dimension will be smaller than
 * specified. Still, the scale parameter is applied after this width/height scaling and if after that the dimensions are
 * too large for the page, the image still gets scaled down afterwards.
 *
 * Returns a table with as many values as images were passed. A value of type lightuserdata represents the reference to
 * the image, while on error the value corresponding to the image will be a string with the error message. If the
 * parameters don't fit at all, a real lua error might be thrown immediately.
 *
 * Example 1: local refs = app.addImages{images={{path="/media/data/myImg.png", x=10, y=20, scale=2},
 *                                            {path="/media/data/myImg2.png", maxHeight=300, aspectRatio=true}},
 *                                    allowUndoRedoAction="grouped",
 *                                            }
 * Example 2: local refs = app.addImages{images={{data="<binary image data>", x=100, y=200, maxHeight=300,
 * maxWidth=400}}}
 */
static int applib_addImages(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();

    // Discard any extra arguments passed in
    lua_settop(L, 1);

    luaL_checktype(L, 1, LUA_TTABLE);
    lua_newtable(L);  // table for return values

    lua_getfield(L, 1, "images");
    if (!lua_istable(L, -1)) {
        return luaL_error(L, "Missing image table!");
    }
    // stack now has the following:
    //    1 = global params table
    //    2 = table for return value
    //    3 = images table

    auto cntParams = static_cast<int>(lua_rawlen(L, -1));

    std::vector<const Element*> images{};

    for (int imgParam{1}; imgParam <= cntParams; imgParam++) {
        lua_pushinteger(L, imgParam);
        lua_gettable(L, -2);
        luaL_checktype(L, -1, LUA_TTABLE);

        lua_getfield(L, -1, "path");
        lua_getfield(L, -2, "data");
        lua_getfield(L, -3, "x");
        lua_getfield(L, -4, "y");
        lua_getfield(L, -5, "maxWidth");
        lua_getfield(L, -6, "maxHeight");
        lua_getfield(L, -7, "scale");
        lua_getfield(L, -8, "aspectRatio");

        // stack now has the following:
        //    1 = global params table
        //    2 = table for return value
        //    3 = images table
        //   -9 = current img-params table
        //   -8 = filepath
        //   -7 = image data
        //   -6 = x coordinate
        //   -5 = y coordinate
        //   -4 = maxWidth (in pixel)
        //   -3 = maxHeight (in pixel)
        //   -2 = scale
        //   -1 = aspectRatio

        // fetch the parameters and check for validity. If parameter is invalid -> hard error
        double x = luaL_optnumber(L, -6, 0);
        double y = luaL_optnumber(L, -5, 0);

        int maxHeightParam = static_cast<int>(luaL_optinteger(L, -3, -1));
        if (maxHeightParam <= 0 && maxHeightParam != -1) {
            return luaL_error(L, "Invalid height given, must be positive integer or -1 to deactivate manual setting.");
        }

        int maxWidthParam = static_cast<int>(luaL_optinteger(L, -4, -1));
        if (maxWidthParam <= 0 && maxWidthParam != -1) {
            return luaL_error(L, "Invalid width given, must be positive integer or -1 to deactivate manual setting.");
        }

        double scale = luaL_optnumber(L, -2, 1);
        if (scale <= 0) {
            return luaL_error(L, "Invalid scale given, must be a positive number.");
        }

        bool aspectRatio{true};
        if (!lua_isnil(L, -1)) {
            // use the typical lua version of booleans (everything different than false (any set value) is true)
            aspectRatio = lua_toboolean(L, -1);
        }

        const char* path = luaL_optstring(L, -8, nullptr);
        size_t dataLen = 0;
        const char* data = luaL_optlstring(L, -7, nullptr, &dataLen);
        if (!path && !data) {
            return luaL_error(L, "no 'path' parameter and no image 'data' was provided.");
        }
        if (path && data) {
            return luaL_error(L,
                              "both 'path' parameter and image 'data' were provided. Only one should be specified. ");
        }

        lua_pop(L, 9);  // pop the params we fetched from the global param-table from the stack
        // stack now has the following:
        //    1 = global params table
        //    2 = table for return value
        //    3 = images table

        lua_pushinteger(L, imgParam);  // index for return table entry

        std::unique_ptr<Image> img;
        if (path) {
            fs::path p(path);
            if (p.empty() || !fs::exists(p)) {
                lua_pushfstring(L, "Error: file '%s' does not exist.", path);  // soft error
                lua_settable(L, -4);                                           // insert
                continue;
            }

            img = ImageHandler::createImageFromFile(p);
            if (!img) {
                lua_pushfstring(L, "Error: creating the image (%s) failed.", path);  // soft error
                lua_settable(L, -4);                                                 // insert
                continue;
            }
        } else {  // data was provided instead
            img = std::make_unique<Image>();
            img->setImage(std::string(data, dataLen));
        }

        auto [width, height] = img->getNaturalSize();

        // apply width/height parameter
        if (maxWidthParam != -1 && maxHeightParam != -1) {
            // both width and height are set
            if (aspectRatio) {
                double scale_y{static_cast<double>(maxHeightParam) / height};
                double scale_x{static_cast<double>(maxWidthParam) / width};
                double scale{std::min(scale_y, scale_x)};

                height *= scale;
                width *= scale;
            } else {
                width = maxWidthParam;
                height = maxHeightParam;
            }
        } else if (maxWidthParam != -1 && maxHeightParam == -1) {
            // maxHeight is set
            if (aspectRatio) {
                height = height / width * maxWidthParam;
            }
            width = maxWidthParam;
        } else if (maxHeightParam != -1 && maxWidthParam == -1) {
            // maxWidth is set
            if (aspectRatio) {
                width = width / height * maxHeightParam;
            }
            height = maxHeightParam;
        }

        // apply scale option
        width *= scale;
        height *= scale;

        PageRef page = control->getCurrentPage();

        // scale down keeping the current aspect ratio after the manual scaling to fit the image on the page
        // if the image already fits on the screen, no other scaling is applied here
        // already sets width/height in the image
        ImageHandler::automaticScaling(*img, {x, y, width, height}, page);

        // store the image to later build the undo/redo action chain
        images.push_back(img.get());

        auto ptr = static_cast<void*>(img.get());
        bool succ = ImageHandler::addImageToDocument(std::move(img), page, control, false);
        if (!succ) {
            lua_pushfstring(L, "Error: Inserting the image (%s) failed.", path);  // soft error
            lua_settable(L, -4);
        }
        lua_pushlightuserdata(L, ptr);  // value
        lua_settable(L, -4);            // insert
    }
    // Check how the user wants to handle undoing
    lua_getfield(L, 1, "allowUndoRedoAction");
    const char* allowUndoRedoAction = luaL_optstring(L, -1, "grouped");
    lua_pop(L, 2);
    handleUndoRedoActionHelper(L, control, allowUndoRedoAction, images);

    return 1;
}

/**
 * Puts a Lua Table of the Images (from the selection tool / selected layer / selected page / all document) onto the
 * stack. When called with "page" to retrieve all elements on the current page, it also adds a field "layer" for
 * the layer containing the element, and when called with "all" it additionally adds a field "page" containing its page
 * index together with its layer (all of them being indexed from 1).
 *
 * Is inverse to app.addImages
 *
 * @param type string "selection" or "layer" or "page" or "all"
 * @return {x:number, y:number, width:number, height:number, data:string, format:string, imageWidth:number,
 * imageHeight:number, ref:lightuserdata, page:number|nil, layer:number|nil}[] images
 *
 * Required argument: type ("selection" or "layer" or "page" or "all")
 *
 * Example: local images = app.getImages("selection")
 *
 * return value:
 * {
 *     {
 *         ["x"] = number,
 *         ["y"] = number,
 *         ["width"] = number,    (width when inserted into Xournal++)
 *         ["height"] = number,   (height when inserted into Xournal++)
 *         ["data"] = string,
 *         ["format"] = string,
 *         ["imageWidth"] = integer,
 *         ["imageHeight"] = integer,
 *         ["ref"] = userdata: 0x5f644c0700d0
 *         ["page"] = 1, -- Only present when called with "all"
 *         ["layer"] = 1, -- Only present when called with "all" or "page"
 *     },
 *     {
 *         ...
 *     },
 *     ...
 * }
 */
static int applib_getImages(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    std::string type = luaL_checkstring(L, 1);
    Control* control = plugin->getControl();

    // Discard any extra arguments passed in
    lua_settop(L, 1);

    auto lock = std::shared_lock(*control->getDocument());
    const auto& [err, elements] = getElementsFromHelper(control, type, ELEMENT_IMAGE);
    if (err.has_value()) {
        return luaLErrorAfterUnlock(L, lock, err.value());
    }

    lua_newtable(L);  // create table of all images
    int currImageNo = 0;

    for (const auto [e, page_nb, layer]: elements) {
        auto* im = static_cast<const Image*>(e);
        lua_pushinteger(L, ++currImageNo);  // index for later (settable)
        lua_newtable(L);                    // create table for current image


        auto [x, y] = im->getOrigin();
        // "x": number
        lua_pushnumber(L, x);
        lua_setfield(L, -2, "x");

        // "y": number
        lua_pushnumber(L, y);
        lua_setfield(L, -2, "y");

        const auto& box = im->getBoundingBox();
        // "width": number
        lua_pushnumber(L, box.width);
        lua_setfield(L, -2, "width");

        // "height": number
        lua_pushnumber(L, box.height);
        lua_setfield(L, -2, "height");

        // data: string (can be optimized via lual_Buffer)
        lua_pushlstring(L, reinterpret_cast<const char*>(im->getRawData()), im->getRawDataLength());
        lua_setfield(L, -2, "data");

        // format: string
        lua_pushstring(L, gdk_pixbuf_format_get_name(im->getImageFormat()));
        lua_setfield(L, -2, "format");

        auto imageSize = im->getNaturalSize();
        // image width: integer
        lua_pushinteger(L, round_cast<int>(imageSize.width));
        lua_setfield(L, -2, "imageWidth");
        // image height: integer
        lua_pushinteger(L, round_cast<int>(imageSize.height));
        lua_setfield(L, -2, "imageHeight");

        lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(im)));
        lua_setfield(L, -2, "ref");

        if (layer.has_value()) {
            lua_pushinteger(L, as_signed(layer.value()));
            lua_setfield(L, -2, "layer");  // add layer to text
        }

        if (page_nb.has_value()) {
            lua_pushinteger(L, as_signed(page_nb.value()));
            lua_setfield(L, -2, "page");  // add page to text
        }

        lua_settable(L, -3);  // add image to table
    }
    return 1;
}

/**
 * Get the plugin's folder for writing one of
 * - config files
 * - data files
 * - state files
 * and forces it to exist.
 *
 * @param type string "config", "data" or "state"
 * @return string file path
 *
 * Example 1: local configFolder = app.getFolder("config")
 *
 * Example 2: local stateFolder = app.getFolder("state")
 *
 */
static int applib_getFolder(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    auto pluginName = plugin->getName();

    // Discard any extra arguments passed in
    lua_settop(L, 1);
    const char* type = luaL_checkstring(L, 1);
    fs::path p{};
    if (strcmp(type, "config") == 0) {
        p = Util::getConfigSubfolder("plugin-settings");
    } else if (strcmp(type, "state") == 0) {
        p = Util::getStateSubfolder("plugin-state");
    } else if (strcmp(type, "data") == 0) {
        p = Util::getDataSubfolder("plugin-data");
    } else {
        return luaL_error(L, "Unsupported folder type '%s'", type);
    }
    p /= pluginName;
    Util::ensureFolderExists(p);
    lua_pushstring(L, p.string().c_str());
    return 1;
}

/**
 * Clears a selection by releasing its elements to the current layer.
 *
 * Example: app.clearSelection()
 *
 */
static int applib_clearSelection(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    XournalView* xournal = control->getWindow()->getXournal();
    xournal->clearSelection();
    return 0;
}

/**
 * Adds those elements from the current layer to the current selection,
 * whose addresses are in refs. If there is no selection create one.
 *
 * @param refs lightuserdata[] references to elements from the current layer
 *
 * Required argument: refs
 *
 * Example: local refs = app.addStrokes( <some stroke data> )
 *          app.addToSelection(refs)
 *
 */
static int applib_addToSelection(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    PageRef page = control->getCurrentPage();
    XournalView* xournal = control->getWindow()->getXournal();
    EditSelection* sel = xournal->getSelection();
    XojPageView* view = xournal->getViewFor(control->getCurrentPageNo());

    std::unordered_set<void*> refs;
    // stack now contains: -1 => table
    lua_pushnil(L);
    // stack now contains: -1 => nil; -2 => table
    while (lua_next(L, -2)) {
        // stack now contains: -1 => value; -2 => key; -3 => table
        void* ref = lua_touserdata(L, -1);
        refs.emplace(ref);
        lua_pop(L, 1);
        // stack now contains: -1 => key; -2 => table
    }
    // stack now contains: -1 => table
    lua_pop(L, 1);  // Stack is now the same as it was on entry to this function

    InsertionOrderRef insertionOrder;
    insertionOrder.reserve(refs.size());
    Element::Index n = 0;
    for (auto&& e: page->getSelectedLayer()->getElementsView()) {
        if (refs.count(const_cast<void*>(static_cast<const void*>(e)))) {
            insertionOrder.emplace_back(e, n++);
        }
    }

    auto newSel = sel ? SelectionFactory::addElementsFromActiveLayer(control, sel, insertionOrder) :
                        SelectionFactory::createFromElementsOnActiveLayer(control, page, view, insertionOrder);
    xournal->setSelection(newSel.release());

    return 0;
}


/**
 * Registers a new placeholder label for the toolbar.
 *
 * @param id string: The placeholder ID (must be unique for each placeholder)
 * @param description string: The label description shown in the toolbar
 *
 * Example:
 *   app.registerPlaceholder("vi-mode", "Current mode")
 *
 * The placeholder can then be updated with app.setPlaceholderValue(id, value).
 */
static int applib_registerPlaceholder(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    const char* id = luaL_checkstring(L, 1);
    const char* description = luaL_checkstring(L, 2);
    plugin->registerPlaceholder(id, description);
    return 0;
}


/**
 * Set the value of a plugin placeholder label in the toolbar.
 *
 * @param id string: The placeholder ID
 * @param value string: The value to display
 *
 * Example: app.setPlaceholderValue("vi-mode", "Current mode")
 * Updates the toolbar placeholder with the given value.
 */
static int applib_setPlaceholderValue(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    const char* id = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    plugin->setPlaceholderValue(id, value);
    return 0;
}

/**
 * Helper function to check if a font family exists on the system
 *
 * @param fontName The font family name to validate
 * @return true if the font family exists, false otherwise
 */
static bool isFontFamilyAvailable(const std::string& fontName) {
    if (fontName.empty()) {
        return false;
    }

    PangoFontMap* fontMap = pango_cairo_font_map_get_default();
    if (!fontMap) {
        return false;
    }

    PangoFontFamily** families = nullptr;
    int nFamilies = 0;
    pango_font_map_list_families(fontMap, &families, &nFamilies);

    if (!families) {
        return false;
    }

    bool found = false;
    for (int i = 0; i < nFamilies; i++) {
        const char* familyName = pango_font_family_get_name(families[i]);
        if (familyName && fontName == familyName) {
            found = true;
            break;
        }
    }

    g_free(families);
    return found;
}

/**
 * Helper function to validate a complete font description including style, weight, etc.
 *
 * @param fontDescription The Pango font description string (e.g., "Arial Bold 12")
 * @return true if the font can be loaded, false otherwise
 */
static bool isFontDescriptionValid(const std::string& fontDescription) {
    if (fontDescription.empty()) {
        return false;
    }

    PangoFontMap* fontMap = pango_cairo_font_map_get_default();
    if (!fontMap) {
        return false;
    }

    // Create a temporary Pango context
    xoj::util::GObjectSPtr<PangoContext> context(pango_font_map_create_context(fontMap), xoj::util::adopt);
    if (!context) {
        return false;
    }

    // Parse the font description (PangoFontDescription is a boxed type, not GObject)
    PangoFontDescription* desc = pango_font_description_from_string(fontDescription.c_str());
    if (!desc) {
        return false;
    }

    // Try to load the font - this will find the best match
    // If the family doesn't exist at all, we should check that separately
    const char* family = pango_font_description_get_family(desc);
    bool familyValid = true;
    if (family) {
        familyValid = isFontFamilyAvailable(family);
    }

    // Load the font to verify it can be resolved with the specified attributes
    bool result = false;
    if (familyValid) {
        xoj::util::GObjectSPtr<PangoFont> font(pango_font_map_load_font(fontMap, context.get(), desc),
                                               xoj::util::adopt);
        result = (font != nullptr);
    }

    // Free the font description
    pango_font_description_free(desc);

    // If we got a font back, the description is valid (Pango will find closest match for style/weight)
    return result;
}

/**
 * Get list of available font families on the system
 *
 * @return table: A table containing:
 *                - families: array of font family names
 *                - current: index of the currently selected font (or nil if not found)
 *
 * Example:
 *   local fonts = app.getFonts()
 *   for i, family in ipairs(fonts.families) do
 *       print(i, family)
 *   end
 *   print("Current font index:", fonts.current)
 */
static int applib_getFonts(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Settings* settings = control->getSettings();

    // Get the current font name for comparison
    std::string currentFontName = settings->getFont().getName();

    // Get the default Pango font map
    PangoFontMap* fontMap = pango_cairo_font_map_get_default();
    if (!fontMap) {
        return luaL_error(L, "Failed to get font map");
    }

    // Get font families
    PangoFontFamily** families = nullptr;
    int nFamilies = 0;
    pango_font_map_list_families(fontMap, &families, &nFamilies);

    // Create result table
    lua_newtable(L);

    // Create families array
    lua_newtable(L);
    int currentIndex = -1;
    for (int i = 0; i < nFamilies; i++) {
        const char* familyName = pango_font_family_get_name(families[i]);
        lua_pushstring(L, familyName);
        lua_rawseti(L, -2, i + 1);  // Lua arrays are 1-indexed

        // Check if this is the current font
        if (currentIndex == -1 && currentFontName == familyName) {
            currentIndex = i + 1;  // Lua is 1-indexed
        }
    }
    lua_setfield(L, -2, "families");

    // Set current index (or nil if not found)
    if (currentIndex != -1) {
        lua_pushinteger(L, currentIndex);
    } else {
        lua_pushnil(L);
    }
    lua_setfield(L, -2, "current");

    // Free the families array
    g_free(families);

    return 1;
}

/**
 * Get the current font for text tool
 *
 * @return table: A table with 'name' and 'size' fields representing the current font
 *
 * Example:
 *   local font = app.getFont()
 *   print(font.name)  -- "Arial"
 *   print(font.size)  -- 12
 */
static int applib_getFont(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Settings* settings = control->getSettings();

    XojFont& currentFont = settings->getFont();

    lua_newtable(L);
    lua_pushstring(L, currentFont.getName().c_str());
    lua_setfield(L, -2, "name");
    lua_pushnumber(L, currentFont.getSize());
    lua_setfield(L, -2, "size");

    return 1;
}

/**
 * Set the current font for text tool
 *
 * @param font string|table: Either a Pango-style font description string (e.g., "Arial 12")
 *                           or a table with 'name' and/or 'size' fields
 *
 * The font family name is validated against the system's available fonts.
 * If the font is not available, an error is raised.
 *
 * Examples:
 *   app.setFont("Arial 12")
 *   app.setFont({name = "Arial", size = 12})
 *   app.setFont({name = "Arial"})  -- Only change font name
 *   app.setFont({size = 14})       -- Only change font size
 */
static int applib_setFont(lua_State* L) {
    Plugin* plugin = Plugin::getPluginFromLua(L);
    Control* control = plugin->getControl();
    Settings* settings = control->getSettings();

    // Ensure an argument was provided
    if (lua_gettop(L) < 1) {
        return luaL_error(L, "setFont requires one argument (string or table)");
    }

    XojFont newFont;

    // Parse font specification based on argument type
    if (lua_isstring(L, 1)) {
        // Handle Pango font description string
        const char* fontDesc = luaL_checkstring(L, 1);

        // Validate the complete font description (family + style/weight)
        if (!isFontDescriptionValid(fontDesc)) {
            return luaL_error(L, "Font description '%s' is not valid or not available on this system", fontDesc);
        }

        newFont = XojFont(fontDesc);

        // XojFont constructor handles format validation for string input
        if (newFont.getName().empty() || newFont.getSize() <= 0) {
            return luaL_error(L, "Invalid font specification");
        }
    } else if (lua_istable(L, 1)) {
        // Handle table - allow partial updates
        lua_getfield(L, 1, "name");
        lua_getfield(L, 1, "size");

        bool hasName = !lua_isnil(L, -2);
        bool hasSize = !lua_isnil(L, -1);

        // Validate inputs early
        if (!hasName && !hasSize) {
            lua_pop(L, 2);
            return luaL_error(L, "Font table must contain at least 'name' or 'size' field");
        }

        // Get current font for partial updates
        XojFont& currentFont = settings->getFont();
        std::string currentName = currentFont.getName();
        double currentSize = currentFont.getSize();

        // Extract and validate name if provided
        const char* name = currentName.c_str();
        if (hasName) {
            if (!lua_isstring(L, -2)) {
                lua_pop(L, 2);
                return luaL_error(L, "Font name must be a string");
            }
            name = lua_tostring(L, -2);
            if (strlen(name) == 0) {
                lua_pop(L, 2);
                return luaL_error(L, "Font name cannot be empty");
            }
            // Validate that the font family exists on the system
            if (!isFontFamilyAvailable(name)) {
                lua_pop(L, 2);
                return luaL_error(L, "Font family '%s' is not available on this system", name);
            }
        }

        // Extract and validate size if provided
        double size = currentSize;
        if (hasSize) {
            if (!lua_isnumber(L, -1)) {
                lua_pop(L, 2);
                return luaL_error(L, "Font size must be a number");
            }
            size = lua_tonumber(L, -1);
            if (!std::isfinite(size)) {
                lua_pop(L, 2);
                return luaL_error(L, "Font size must be a finite number");
            }
            if (size <= 0) {
                lua_pop(L, 2);
                return luaL_error(L, "Font size must be positive");
            }
        }

        lua_pop(L, 2);

        newFont = XojFont(name, size);
    } else {
        return luaL_error(L, "Font must be either a string or a table with 'name' and/or 'size' fields");
    }

    // Set the font and trigger UI update
    settings->setFont(newFont);
    std::string fontStr = newFont.asString();
    control->getActionDatabase()->fireChangeActionState(Action::FONT, fontStr.c_str());

    return 0;
}

static const luaL_Reg applib[] = {
        {"msgbox", applib_msgbox},  // Todo(gtk4) remove this deprecated function
        {"openDialog", applib_openDialog},
        {"getActionState", applib_getActionState},
        {"changeActionState", applib_changeActionState},
        {"activateAction", applib_activateAction},
        {"getPageLabel", applib_getPageLabel},
        {"glib_rename", applib_glib_rename},
        {"saveAs", applib_saveAs},  // Todo(gtk4) remove this deprecated function
        {"fileDialogSave", applib_fileDialogSave},
        {"registerUi", applib_registerUi},
        {"uiAction", applib_uiAction},            // Todo(gtk4) remove this deprecated function
        {"sidebarAction", applib_sidebarAction},  // Todo(gtk4) remove this deprecated function
        {"layerAction", applib_layerAction},      // Todo(gtk4) remove this deprecated function
        {"showFloatingToolbox", applib_showFloatingToolbox},
        {"changeToolColor", applib_changeToolColor},
        {"getColorPalette", applib_getColorPalette},
        {"changeCurrentPageBackground", applib_changeCurrentPageBackground},
        {"changeBackgroundPdfPageNr", applib_changeBackgroundPdfPageNr},
        {"getToolInfo", applib_getToolInfo},
        {"getFolder", applib_getFolder},
        {"getSidebarPageNo", applib_getSidebarPageNo},  // Todo(gtk4) remove this deprecated function
        {"setSidebarPageNo", applib_setSidebarPageNo},  // Todo(gtk4) remove this deprecated function
        {"getDocumentStructure", applib_getDocumentStructure},
        {"scrollToPage", applib_scrollToPage},
        {"scrollToPos", applib_scrollToPos},
        {"getScrollPos", applib_getScrollPos},
        {"setCurrentPage", applib_setCurrentPage},
        {"setPageSize", applib_setPageSize},
        {"setCurrentLayer", applib_setCurrentLayer},
        {"setLayerVisibility", applib_setLayerVisibility},
        {"setCurrentLayerName", applib_setCurrentLayerName},
        {"setBackgroundName", applib_setBackgroundName},
        {"getDisplayDpi", applib_getDisplayDpi},
        {"getZoom", applib_getZoom},
        {"setZoom", applib_setZoom},
        {"export", applib_export},
        {"addStrokes", applib_addStrokes},
        {"addSplines", applib_addSplines},
        {"addImages", applib_addImages},
        {"addTexImages", applib_addTexImages},
        {"addTexts", applib_addTexts},
        {"addLinks", applib_addLinks},
        {"addToSelection", applib_addToSelection},
        {"clearSelection", applib_clearSelection},
        {"getFilePath", applib_getFilePath},  // Todo(gtk4) remove this deprecated function
        {"fileDialogOpen", applib_fileDialogOpen},
        {"refreshPage", applib_refreshPage},
        {"getStrokes", applib_getStrokes},
        {"getImages", applib_getImages},
        {"getTexts", applib_getTexts},
        {"getLinks", applib_getLinks},
        {"openFile", applib_openFile},
        {"registerPlaceholder", applib_registerPlaceholder},
        {"setPlaceholderValue", applib_setPlaceholderValue},
        {"getFonts", applib_getFonts},
        {"getFont", applib_getFont},
        {"setFont", applib_setFont},
        // Placeholder
        // {"MSG_BT_OK", nullptr},
        {nullptr, nullptr}};

/**
 * Open application Library
 */
inline int luaopen_app(lua_State* L) {
    luaL_newlib(L, applib);

    lua_newtable(L);  // table of constants
    // ToolType enum
    for (unsigned int i = 0; i < TOOL_END_ENTRY; i++) {
        auto toolType = static_cast<ToolType>(i);
        std::string s = toolTypeToString(toolType).data();
        std::string key = "Tool_" + s;
        lua_pushinteger(L, i);  // value
        lua_setfield(L, -2, key.c_str());
    }
    // ToolSize enum
    for (unsigned int i = 0; i <= TOOL_SIZE_NONE; i++) {
        auto toolSize = static_cast<ToolSize>(i);
        std::string s = toolSizeToString(toolSize).data();
        std::string key = "ToolSize_" + s;
        lua_pushinteger(L, i);  // value
        lua_setfield(L, -2, key.c_str());
    }
    // EraserType enum
    for (unsigned int i = 0; i <= ERASER_TYPE_DELETE_STROKE; i++) {
        auto eraserType = static_cast<EraserType>(i);
        std::string s = eraserTypeToString(eraserType).data();
        std::string key = "EraserType_" + s;
        lua_pushinteger(L, i);  // value
        lua_setfield(L, -2, key.c_str());
    }
    // EditSelection::OrderChange enum
    for (auto change: EditSelection::allChanges) {
        std::string s = EditSelection::orderChangeToString(change).data();
        std::string key = "OrderChange_" + s;
        lua_pushinteger(L, static_cast<int>(change));  // value
        lua_setfield(L, -2, key.c_str());
    }


    // TextAlignment enum
    for (auto align: TextAlignment::allAlignments) {
        std::string s = TextAlignment::alignmentToString(align).data();
        std::string key = "Alignment_" + s;
        lua_pushinteger(L, static_cast<int>(align));  // value
        lua_setfield(L, -2, key.c_str());
    }


    lua_setfield(L, -2, "C");

    return 1;
}

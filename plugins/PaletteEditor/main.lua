-- Palette Editor for Xournal++ 1.3+
-- Adds an "Edit colors..." button to Edit > Preferences > Palette.
--
-- Palettes in the user folder are edited in place. Built-in palettes are never
-- changed: editing one saves a copy in the user folder and switches to it.

local Gtk, GLib, Gio, GdkPixbuf, Gdk, GObject

local PREFERENCES = "preferences"
local silent = false -- true while the plugin itself drives the Preferences window

local function report(text) io.stderr:write("PaletteEditor: ", text, "\n") io.stderr:flush() end

---------------------------------------------------------------------------
-- Palette files (.gpl)
---------------------------------------------------------------------------

local function trim(s) return (s:gsub("^%s+", ""):gsub("%s+$", "")) end

-- Xournal++ reads "a: b" as a header and shows palette names as markup, so
-- these characters would break the file or the Preferences window.
local function cleanText(s, fallback)
  s = trim((s or ""):gsub("[<>&:%c]", " "):gsub("%s+", " "))
  return s ~= "" and s or fallback
end

local function parsePalette(text)
  local pal = { name = "", extra = {}, colors = {} }
  local first = true
  for line in (text:gsub("\r\n", "\n") .. "\n"):gmatch("(.-)\n") do
    if first then
      first = false -- "GIMP Palette"
    elseif line:match("^#") then
      if #pal.colors == 0 and trim(line) ~= "#" then pal.extra[#pal.extra + 1] = line end
    else
      local r, g, b, name = line:match("^%s*(%d+)%s+(%d+)%s+(%d+)%s*(.-)%s*$")
      if r then
        pal.colors[#pal.colors + 1] = {
          r = math.min(255, math.tointeger(tonumber(r))),
          g = math.min(255, math.tointeger(tonumber(g))),
          b = math.min(255, math.tointeger(tonumber(b))),
          name = name,
        }
      else
        local key, value = line:match("^%s*(.-)%s*:%s*(.-)%s*$")
        if key == "Name" then
          pal.name = value
        elseif key then
          pal.extra[#pal.extra + 1] = line
        end
      end
    end
  end
  return pal
end

local function formatPalette(pal)
  local out = { "GIMP Palette", "Name: " .. cleanText(pal.name, "My Palette") }
  for _, line in ipairs(pal.extra) do out[#out + 1] = line end
  out[#out + 1] = "#"
  for i, c in ipairs(pal.colors) do
    out[#out + 1] = string.format("%d %d %d %s", c.r, c.g, c.b, cleanText(c.name, "Color " .. i))
  end
  return table.concat(out, "\n") .. "\n"
end

local function readFile(path)
  -- Depending on the library version, the success flag may or may not be returned
  local a, b = GLib.file_get_contents(path)
  local contents = b
  if type(a) ~= "boolean" then contents = a end
  if type(contents) == "userdata" then contents = tostring(contents) end
  return type(contents) == "string" and contents or nil
end

local function writeFile(path, text)
  local ok, err = GLib.file_set_contents(path, text)
  if not ok then return false, tostring(err) end
  return readFile(path) == text, "the file could not be read back"
end

local function exists(path) return GLib.file_test(path, { "EXISTS" }) end

---------------------------------------------------------------------------
-- Finding things in the Preferences window
---------------------------------------------------------------------------

local function findById(widget, id)
  if Gtk.Buildable.get_name(widget) == id then return widget end
  if Gtk.Container:is_type_of(widget) then
    for _, child in ipairs(widget:get_children()) do
      local hit = findById(child, id)
      if hit then return hit end
    end
  end
  return nil
end

local function findPreferences()
  for _, win in ipairs(Gtk.Window.list_toplevels()) do
    if Gtk.Buildable.get_name(win) == "settingsDialog" and win:get_visible() then return win end
  end
  return nil
end

local function inspect(win)
  local ui = {
    win = win,
    tab = findById(win, "paletteTabBox"),
    list = findById(win, "paletteListBox"),
    ok = findById(win, "btOk"),
    explain = findById(win, "colorPaletteExplainLabel"),
  }
  if not (ui.tab and ui.list and ui.ok and ui.explain) then return nil end

  -- The explanation text links to the built-in folder first, then the user folder.
  local links = {}
  for href, text in ui.explain:get_label():gmatch('<a href="(.-)">(.-)</a>') do
    links[#links + 1] = { dir = GLib.filename_from_uri((href:gsub("&amp;", "&"))), text = text }
  end
  if #links < 2 then return nil end
  ui.builtin, ui.user = links[1], links[2]
  return ui
end

-- Each palette row shows its name and, below, "<folder label>/ <file name>"
local function rowInfo(ui, row)
  if not row then return nil end
  local content = row:get_child()
  if not (content and Gtk.Box:is_type_of(content)) then return nil end
  local parts = content:get_children()
  local labels = parts[1] and Gtk.Container:is_type_of(parts[1]) and parts[1]:get_children()
  if not labels or not labels[2] then return nil end
  local folder, file = labels[2]:get_text():match("^%S+ (.-)/%s*(.+)$")
  if not file then return nil end
  local userPath = GLib.build_filenamev({ ui.user.dir, file })
  local isUser = folder == ui.user.text or (folder ~= ui.builtin.text and exists(userPath))
  return {
    row = row, nameLabel = labels[1], icons = parts[2], file = file, isUser = isUser,
    path = isUser and userPath or GLib.build_filenamev({ ui.builtin.dir, file }),
  }
end

local function findRow(ui, predicate)
  for _, row in ipairs(ui.list:get_children()) do
    local info = rowInfo(ui, row)
    if info and predicate(info) then return info end
  end
  return nil
end

---------------------------------------------------------------------------
-- Making Xournal++ use the saved colors without a restart
---------------------------------------------------------------------------

-- Opens Preferences, lets `choose` pick a palette row, confirms, and calls `after`.
local function driveOnce(choose, after)
  silent = true
  local ok, err = pcall(function()
    app.activateAction(PREFERENCES)
    local win = findPreferences()
    if not win then return end
    win:set_opacity(0)
    local ui = inspect(win)
    local target = ui and choose(ui)
    if target then
      if after then
        win.on_destroy = function() GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, function() after() return false end) end
      end
      ui.list:select_row(target.row)
      ui.ok:clicked()
    else
      win:close()
    end
  end)
  silent = false
  if not ok then report(tostring(err)) end
end

local function samePath(path) return function(info) return info.path == path end end

-- Xournal++ only re-reads a palette when a different one is chosen. So for the
-- palette already in use: switch to another one, then straight back.
local function activate(path)
  local function choose(ui) return findRow(ui, samePath(path)) end
  driveOnce(function(ui)
    local current = rowInfo(ui, ui.list:get_selected_row())
    if current and current.path == path then
      return findRow(ui, function(info) return info.path ~= path end)
    end
    return choose(ui)
  end, function()
    driveOnce(function(ui)
      local current = rowInfo(ui, ui.list:get_selected_row())
      if current and current.path == path then return nil end
      return choose(ui)
    end)
  end)
end

---------------------------------------------------------------------------
-- Toolbar buttons
---------------------------------------------------------------------------

-- Makes sure the toolbar in use has a button for each of `count` colors, by adding
-- the missing COLOR(n) items to toolbar.ini (read by Xournal++ when it starts).
-- Returns how many were added, or nil if the toolbar is not a custom one.
local function addToolbarButtons(configDir, count)
  local settings = readFile(GLib.build_filenamev({ configDir, "settings.xml" }))
  local iniPath = GLib.build_filenamev({ configDir, "toolbar.ini" })
  local ini = exists(iniPath) and readFile(iniPath)
  local toolbar = settings and settings:match('name="selectedToolbar" value="(.-)"')
  if not (ini and toolbar) then return nil end
  toolbar = toolbar:gsub("&lt;", "<"):gsub("&gt;", ">"):gsub("&quot;", '"'):gsub("&apos;", "'"):gsub("&amp;", "&")

  local _, headEnd = ("\n" .. ini):find("\n[" .. toolbar .. "]", 1, true)
  if not headEnd then return nil end
  local from = headEnd -- position in `ini` just after the section title
  local to = ini:find("\n[", from, true) or #ini + 1
  local section = ini:sub(from, to - 1)

  local present, highest, highestEnd = {}, -1, nil
  for digits, stop in section:gmatch("COLOR%((%d+)%)()") do
    local n = math.tointeger(tonumber(digits))
    present[n] = true
    if n > highest then highest, highestEnd = n, stop end
  end
  if not highestEnd then return nil end

  local items = {}
  for n = 0, count - 1 do
    if not present[n] then items[#items + 1] = "COLOR(" .. n .. ")" end
  end
  if #items == 0 then return 0 end
  section = section:sub(1, highestEnd - 1) .. "," .. table.concat(items, ",") .. section:sub(highestEnd)
  local ok = writeFile(iniPath, ini:sub(1, from - 1) .. section .. ini:sub(to))
  return ok and #items or nil
end

---------------------------------------------------------------------------
-- Editor window
---------------------------------------------------------------------------

-- Same swatches as the GTK color dialog; one string per column
local PRESETS = {
  "99c1f1 62a0ea 3584e4 1c71d8 1a5fb4", "8ff0a4 57e389 33d17a 2ec27e 26a269",
  "f9f06b f8e45c f6d32d f5c211 e5a50a", "ffbe6f ffa348 ff7800 e66100 c64600",
  "f66151 ed333b e01b24 c01c28 a51d2d", "dc8add c061cb 9141ac 813d9c 613583",
  "cdab8f b5835a 986a44 865e3c 63452c", "ffffff f6f5f4 deddda c0bfbc 9a9996",
  "77767b 5e5c64 3d3846 241f31 000000",
}

local function uniqueFile(dir, name)
  local slug = name:lower():gsub("[^%w]+", "-"):gsub("^%-+", ""):gsub("%-+$", "")
  if slug == "" then slug = "palette" end
  local file, n = slug .. ".gpl", 2
  while exists(GLib.build_filenamev({ dir, file })) do
    file, n = slug .. "-" .. n .. ".gpl", n + 1
  end
  return GLib.build_filenamev({ dir, file })
end

local function message(parent, kind, text)
  local dlg = Gtk.MessageDialog { transient_for = parent, modal = true, message_type = kind, buttons = "OK", text = text }
  dlg:run()
  dlg:destroy()
end

local function swatch(c, width, height)
  local pixbuf = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, false, 8, width, height)
  pixbuf:fill((c.r << 24) | (c.g << 16) | (c.b << 8) | 0xff)
  return pixbuf
end

local function toRgba(c) return Gdk.RGBA { red = c.r / 255, green = c.g / 255, blue = c.b / 255, alpha = 1 } end

local function iconButton(icon, tooltip)
  return Gtk.Button { tooltip_text = tooltip, image = Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.BUTTON) }
end

-- Returns on(object, signal, handler [, detail]) and releaseAll(). Handlers must be
-- detached when their window closes: any that are left crash Xournal++ on exit.
local function connections()
  local list = {}
  local function on(object, signal, handler, detail)
    local id = object["on_" .. signal]:connect(handler, detail)
    list[#list + 1] = { object = object, id = id, signal = signal }
  end
  local function releaseAll()
    for _, c in ipairs(list) do
      if GObject.signal_handler_is_connected(c.object, c.id) then
        GObject.signal_handler_disconnect(c.object, c.id)
      end
    end
    list = {}
  end
  return on, releaseAll
end

local function openEditor(ui, info, onSaved)
  local text = readFile(info.path)
  if not text then message(ui.win, "ERROR", "Could not read " .. info.path) return end
  local pal = parsePalette(text)
  -- Never open an empty editor: saving it would wipe the palette
  if #pal.colors == 0 then message(ui.win, "ERROR", "No colors could be read from " .. info.path) return end
  if not info.isUser then pal.name = pal.name .. " (my copy)" end

  local selected = 1
  local loading = false -- true while the picker is being filled in by the plugin
  local images, labels = {}, {}
  local on, releaseAll = connections()
  local closed = false

  -- Left: the palette -----------------------------------------------------
  local list = Gtk.ListBox { name = "peList", selection_mode = "BROWSE" }
  local scroller = Gtk.ScrolledWindow { hscrollbar_policy = "NEVER", vexpand = true, shadow_type = "IN", width_request = 210 }
  scroller:add(list)
  local add = Gtk.Button { name = "peAdd", label = "Add color", tooltip_text = "Add a color, then pick it on the right" }
  local up = iconButton("go-up-symbolic", "Move up")
  local down = iconButton("go-down-symbolic", "Move down")
  local remove = iconButton("list-remove-symbolic", "Remove this color")
  local listButtons = Gtk.Box { orientation = "HORIZONTAL", spacing = 4 }
  listButtons:pack_start(add, true, true, 0)
  listButtons:pack_start(up, false, false, 0)
  listButtons:pack_start(down, false, false, 0)
  listButtons:pack_start(remove, false, false, 0)
  local left = Gtk.Box { orientation = "VERTICAL", spacing = 6 }
  left:pack_start(scroller, true, true, 0)
  left:pack_start(listButtons, false, false, 0)

  -- Right: swatches and the hue / hex picker, both always visible ---------
  local nameEntry = Gtk.Entry { name = "peColorName", hexpand = true }
  local nameLine = Gtk.Box { orientation = "HORIZONTAL", spacing = 6 }
  nameLine:pack_start(Gtk.Label { label = "Color name" }, false, false, 0)
  nameLine:pack_start(nameEntry, true, true, 0)
  local chooser = Gtk.ColorChooserWidget { name = "peChooser", use_alpha = false, show_editor = true }
  local grid = Gtk.Grid { name = "pePresets", row_spacing = 3, column_spacing = 3, halign = "CENTER" }

  local rowCss = Gtk.CssProvider()
  rowCss:load_from_data("row:selected { background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; }")
  local css = Gtk.CssProvider()
  css:load_from_data("button { padding: 1px; min-width: 0; min-height: 0; }")
  for col, column in ipairs(PRESETS) do
    local row = 0
    for hex in column:gmatch("%x+") do
      local v = tonumber(hex, 16)
      local c = { r = v >> 16, g = (v >> 8) & 255, b = v & 255 }
      local b = Gtk.Button { image = Gtk.Image.new_from_pixbuf(swatch(c, 34, 20)), tooltip_text = "#" .. hex:upper() }
      b:get_style_context():add_provider(css, 600)
      on(b, "clicked", function() chooser:set_rgba(toRgba(c)) end)
      grid:attach(b, col - 1, row, 1, 1)
      row = row + 1
    end
  end
  local right = Gtk.Box { orientation = "VERTICAL", spacing = 10 }
  right:pack_start(nameLine, false, false, 0)
  right:pack_start(grid, false, false, 0)
  right:pack_start(chooser, true, true, 0)

  -- Behaviour -------------------------------------------------------------
  local function showSelected()
    local c = pal.colors[selected]
    loading = true
    nameEntry:set_text(c.name)
    chooser:set_rgba(toRgba(c))
    loading = false
    up:set_sensitive(selected > 1)
    down:set_sensitive(selected < #pal.colors)
    remove:set_sensitive(#pal.colors > 1)
  end

  local function rebuild(select)
    loading = true
    for _, child in ipairs(list:get_children()) do child:destroy() end
    images, labels = {}, {}
    for i, c in ipairs(pal.colors) do
      local row = Gtk.ListBoxRow()
      row:get_style_context():add_provider(rowCss, 600)
      images[i] = Gtk.Image.new_from_pixbuf(swatch(c, 30, 18))
      labels[i] = Gtk.Label { label = c.name, xalign = 0, ellipsize = "END" }
      local line = Gtk.Box { orientation = "HORIZONTAL", spacing = 8, margin = 4 }
      line:pack_start(Gtk.Label { label = tostring(i), width_chars = 2, xalign = 1 }, false, false, 0)
      line:pack_start(images[i], false, false, 0)
      line:pack_start(labels[i], true, true, 0)
      row:add(line)
      list:add(row)
    end
    list:show_all()
    selected = math.max(1, math.min(select, #pal.colors))
    list:select_row(list:get_row_at_index(selected - 1))
    loading = false
    showSelected()
  end

  on(list, "row_selected", function(_, row)
    if loading or not row then return end
    selected = row:get_index() + 1
    showSelected()
  end)
  on(chooser, "notify", function()
    if loading then return end
    local c, v = pal.colors[selected], chooser:get_rgba()
    c.r = math.floor(v.red * 255 + 0.5)
    c.g = math.floor(v.green * 255 + 0.5)
    c.b = math.floor(v.blue * 255 + 0.5)
    images[selected]:set_from_pixbuf(swatch(c, 30, 18))
  end, "rgba")
  on(nameEntry, "changed", function()
    if loading then return end
    pal.colors[selected].name = nameEntry:get_text()
    labels[selected]:set_text(nameEntry:get_text())
  end)
  on(add, "clicked", function()
    local c = pal.colors[selected]
    pal.colors[#pal.colors + 1] = { r = c.r, g = c.g, b = c.b, name = "Color " .. (#pal.colors + 1) }
    rebuild(#pal.colors)
    GLib.timeout_add(GLib.PRIORITY_DEFAULT, 50, function()
      if closed then return false end
      local adj = scroller:get_vadjustment()
      adj:set_value(adj:get_upper())
      return false
    end)
  end)
  local function move(step)
    local other = selected + step
    if not pal.colors[other] then return end
    pal.colors[selected], pal.colors[other] = pal.colors[other], pal.colors[selected]
    rebuild(other)
  end
  on(up, "clicked", function() move(-1) end)
  on(down, "clicked", function() move(1) end)
  on(remove, "clicked", function()
    if #pal.colors < 2 then return end
    table.remove(pal.colors, selected)
    rebuild(selected)
  end)

  -- Window ----------------------------------------------------------------
  local paletteName = Gtk.Entry { name = "pePaletteName", text = pal.name, hexpand = true }
  local top = Gtk.Box { orientation = "HORIZONTAL", spacing = 6 }
  top:pack_start(Gtk.Label { label = "Palette name" }, false, false, 0)
  top:pack_start(paletteName, true, true, 0)

  local middle = Gtk.Box { orientation = "HORIZONTAL", spacing = 14 }
  middle:pack_start(left, false, true, 0)
  middle:pack_start(right, true, true, 0)

  local hint = Gtk.Label {
    label = "Select a color on the left and change it on the right. To add several: Add color, pick it, Add color, pick it…"
      .. (info.isUser and "" or "\nBuilt-in palettes can't be changed, so this is saved as your own copy."),
    wrap = true, xalign = 0, max_width_chars = 60,
  }
  hint:get_style_context():add_class("dim-label")
  local cancel = Gtk.Button { name = "peCancel", label = "Cancel" }
  local save = Gtk.Button { name = "peSave", label = "Save" }
  save:get_style_context():add_class("suggested-action")
  local bottom = Gtk.Box { orientation = "HORIZONTAL", spacing = 6 }
  bottom:pack_end(save, false, false, 0)
  bottom:pack_end(cancel, false, false, 0)

  local body = Gtk.Box { orientation = "VERTICAL", spacing = 10, margin = 12 }
  body:pack_start(top, false, false, 0)
  body:pack_start(middle, true, true, 0)
  body:pack_start(hint, false, false, 0)
  body:pack_start(bottom, false, false, 0)

  local win = Gtk.Window { title = "Edit palette colors", transient_for = ui.win, modal = true,
    destroy_with_parent = true, window_position = "CENTER_ON_PARENT" }
  win:add(body)

  on(win, "destroy", function()
    closed = true
    releaseAll()
  end)
  on(cancel, "clicked", function() win:destroy() end)
  on(save, "clicked", function()
    pal.name = cleanText(paletteName:get_text(), "My Palette")
    for i, c in ipairs(pal.colors) do c.name = cleanText(c.name, "Color " .. i) end
    local path = info.isUser and info.path or uniqueFile(ui.user.dir, pal.name)
    local ok, err = writeFile(path, formatPalette(pal))
    if not ok then message(win, "ERROR", "Could not save the palette:\n" .. tostring(err)) return end
    win:destroy()
    onSaved(path, pal)
  end)
  rebuild(1)
  win:show_all()
  list:get_row_at_index(0):grab_focus()
end

---------------------------------------------------------------------------
-- The button on the Palette tab
---------------------------------------------------------------------------

local function refreshRow(info, pal)
  info.nameLabel:set_text(pal.name)
  if not info.icons then return end
  for _, child in ipairs(info.icons:get_children()) do child:destroy() end
  for _, c in ipairs(pal.colors) do
    info.icons:pack_start(Gtk.Image.new_from_pixbuf(swatch(c, 16, 16)), false, false, 0)
  end
  info.icons:show_all()
end

local function extendPreferences()
  if silent then return end
  local win = findPreferences()
  local ui = win and inspect(win)
  if not ui then return end

  local inUse = rowInfo(ui, ui.list:get_selected_row())
  local on, releaseAll = connections()
  local toActivate -- palette to (re)load once Preferences is closed

  local button = Gtk.Button { name = "peEdit", label = "Edit colors…" }
  local status = Gtk.Label { name = "peStatus", label = "Select a palette above, then edit its colors.", xalign = 0, wrap = true }
  local bar = Gtk.Box { orientation = "HORIZONTAL", spacing = 10, margin = 12 }
  bar:pack_start(button, false, false, 0)
  bar:pack_start(status, true, true, 0)
  ui.tab:pack_end(bar, false, false, 0)
  bar:show_all()

  on(button, "clicked", function()
    local info = rowInfo(ui, ui.list:get_selected_row())
    if not info then status:set_text("Select a palette first.") return end
    openEditor(ui, info, function(path, pal)
      local note
      if info.isUser then
        refreshRow(info, pal)
        if inUse and inUse.path == path then toActivate = path end
        note = "Saved. The toolbar updates when you close Preferences."
      else
        toActivate = path
        note = "Saved as “" .. pal.name .. "”. Xournal++ switches to it when you close Preferences."
      end
      local added = addToolbarButtons(GLib.path_get_dirname(ui.user.dir), #pal.colors)
      if added and added > 0 then
        note = note .. " Restart Xournal++ to see the " .. added .. " new color button" .. (added > 1 and "s." or ".")
      elseif not added then
        note = note .. " Extra colors need their own button: View > Toolbars > Customize."
      end
      status:set_text(note)
    end)
  end)

  on(win, "destroy", function()
    releaseAll()
    if toActivate then
      local path = toActivate
      toActivate = nil
      GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, function() activate(path) return false end)
    end
  end)
end

function initUi()
  local hasLgi, lgi = pcall(require, "LuaGObject")
  if not hasLgi then
    report("LuaGObject is not available: " .. tostring(lgi))
    return
  end
  Gtk = lgi.require("Gtk", "3.0")
  Gdk = lgi.require("Gdk", "3.0")
  GLib, Gio, GdkPixbuf, GObject = lgi.GLib, lgi.Gio, lgi.GdkPixbuf, lgi.GObject

  GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, function()
    local application = Gio.Application.get_default()
    local action = application and application:lookup_action(PREFERENCES)
    if not action then report("Preferences action not found") return false end

    -- Runs right after Xournal++'s own handler has opened the Preferences window
    local onPreferences = action.on_activate:connect(function()
      local ok, err = pcall(extendPreferences)
      if not ok then report(tostring(err)) end
    end)

    -- Xournal++ unloads plugins before it frees its actions. A handler still attached
    -- at that point would crash it on exit, so detach everything when it shuts down.
    local onShutdown
    onShutdown = application.on_shutdown:connect(function()
      local disconnect = GObject.signal_handler_disconnect
      disconnect(action, onPreferences)
      disconnect(application, onShutdown)
      collectgarbage()
      collectgarbage()
    end)
    return false
  end)
end

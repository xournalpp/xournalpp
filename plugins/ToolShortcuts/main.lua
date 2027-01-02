-- One-key shortcuts for tools, page switching and undo.
--
-- The keys are read from shortcuts.ini in the plugin's config folder, which is
-- created with the defaults below on first start.

local function tool(name)
  return function() app.changeActionState("select-tool", app.C["Tool_" .. name]) end
end

local function action(name)
  return function() app.activateAction(name) end
end

-- id in shortcuts.ini, menu text, function, default keys
local ACTIONS = {
  {"pen", "Pen", tool("pen"), "q"},
  {"highlighter", "Highlighter", tool("highlighter"), "w"},
  {"eraser", "Eraser", tool("eraser"), "e"},
  {"select_rectangle", "Select rectangle", tool("selectRect"), "s"},
  {"select_region", "Select region", tool("selectRegion"), ""},
  {"select_object", "Select object", tool("selectObject"), ""},
  {"text", "Text", tool("text"), "t"},
  {"hand", "Hand", tool("hand"), ""},
  {"previous_page", "Previous page", function() app.scrollToPage(-1, true) end, "a, <Control>Left"},
  {"next_page", "Next page", function() app.scrollToPage(1, true) end, "d, <Control>Right"},
  {"undo", "Undo", action("undo"), "z"},
  {"redo", "Redo", action("redo"), ""},
  {"fit_width", "Fit page width", action("zoom-fit"), "f"},
}

local HEADER = [[
# Keys of the ToolShortcuts plugin. Restart Xournal++ after editing.
#
# Write modifiers as <Control>, <Shift> or <Alt>, e.g. <Control><Shift>e
# Separate several keys for the same action with commas.
# Leave the right side empty to turn a shortcut off.
#
# These keys are handled by Xournal++ itself and cannot be used here:
# arrows without Control or Alt, h j k l, digits, Space, Home, End,
# Page_Up, Page_Down.

]]

local callbacks = {}
local overview = {}

local function settingsPath()
  return app.getFolder("config") .. "/shortcuts.ini"
end

local function readSettings()
  local settings = {}
  local file = io.open(settingsPath(), "r")
  if not file then return nil end
  for line in file:lines() do
    local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
    if key then settings[key] = value end
  end
  file:close()
  return settings
end

local function writeDefaults()
  local file = io.open(settingsPath(), "w")
  if not file then return end
  file:write(HEADER)
  for _, a in ipairs(ACTIONS) do file:write(a[1], " = ", a[4], "\n") end
  file:close()
end

function initUi()
  local settings = readSettings()
  if not settings then
    writeDefaults()
    settings = {}
  end

  local usedBy = {}
  for _, a in ipairs(ACTIONS) do
    local id, label, callback, default = a[1], a[2], a[3], a[4]
    for key in (settings[id] or default):gmatch("[^,%s]+") do
      local owner = usedBy[key:lower()]
      if owner then
        overview[#overview + 1] = label .. ": " .. key .. " (ignored, already used by " .. owner .. ")"
      else
        usedBy[key:lower()] = label
        callbacks[#callbacks + 1] = callback
        overview[#overview + 1] = label .. ": " .. key
        app.registerUi({menu = label, callback = "run", mode = #callbacks, accelerator = key})
      end
    end
  end
  app.registerUi({menu = "Show tool shortcuts", callback = "showShortcuts"})
end

function run(index)
  callbacks[index]()
end

function showShortcuts()
  local text = table.concat(overview, "\n") .. "\n\nTo change the keys, edit this file and restart Xournal++:\n" ..
               settingsPath()
  -- the dialog text is Pango markup
  text = text:gsub("&", "&amp;"):gsub("<", "&lt;"):gsub(">", "&gt;")
  app.openDialog(text, {"OK"})
end

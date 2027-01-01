-- Shows faint lines, a grid or dots on the current page, including PDF pages.
--
-- The overlay is an ordinary layer below the other layers, so the eraser does
-- not touch it while another layer is selected. The normal export includes every
-- visible layer, so this plugin has its own PDF export which leaves it out.
--
-- Settings are stored in settings.ini in the plugin's config folder.

local LAYER_PREFIX = "Grid overlay"
local POINTS_PER_MM = 72 / 25.4

local PATTERNS = {"lines", "grid", "dots"}
local COLORS = {
  {"blue", 0x2060c0}, {"gray", 0x404040}, {"green", 0x108040},
  {"red", 0xc02020}, {"orange", 0xd07000}, {"purple", 0x7030a0},
}

local DEFAULTS = {
  pattern = "lines", spacing_mm = 8, strength = 20, color = "blue", line_width = 0.8,
  toggle_key = "g", settings_key = "<Shift>g", export_key = "<Shift>e",
}
local ORDER = {"pattern", "spacing_mm", "strength", "color", "line_width", "toggle_key", "settings_key", "export_key"}

local HEADER = [[
# Settings of the GridOverlay plugin.
#
# pattern:      lines, grid or dots
# spacing_mm:   distance between lines in millimetres, 2 to 50
# strength:     opacity in percent, 5 (very faint) to 100
# color:        blue, gray, green, red, orange, purple or a hex value like 2060c0
# line_width:   in points, 0.1 to 5
# toggle_key, settings_key, export_key: e.g. g or <Control><Shift>g, empty for
#               none; changed keys need a restart of Xournal++

]]

local function clamp(value, low, high)
  return math.max(low, math.min(high, value))
end

local function indexOf(list, value)
  for i, v in ipairs(list) do
    if (type(v) == "table" and v[1] or v) == value then return i end
  end
end

local function settingsPath()
  return app.getFolder("config") .. "/settings.ini"
end

local function colorValue(name)
  local i = indexOf(COLORS, name)
  if i then return COLORS[i][2] end
  return name:match("^%x%x%x%x%x%x$") and tonumber(name, 16)
end

local function loadSettings()
  local s = {}
  for key, value in pairs(DEFAULTS) do s[key] = value end
  local file = io.open(settingsPath(), "r")
  if file then
    for line in file:lines() do
      local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
      if key and DEFAULTS[key] then
        if type(DEFAULTS[key]) == "number" then value = tonumber(value) or DEFAULTS[key] end
        s[key] = value
      end
    end
    file:close()
  end
  if not indexOf(PATTERNS, s.pattern) then s.pattern = DEFAULTS.pattern end
  if not colorValue(s.color) then s.color = DEFAULTS.color end
  s.spacing_mm = clamp(s.spacing_mm, 2, 50)
  s.strength = clamp(s.strength, 5, 100)
  s.line_width = clamp(s.line_width, 0.1, 5)
  return s
end

local function saveSettings(s)
  local file = io.open(settingsPath(), "w")
  if not file then return end
  file:write(HEADER)
  for _, key in ipairs(ORDER) do file:write(key, " = ", tostring(s[key]), "\n") end
  file:close()
end

-- The name tells which settings a layer was drawn with.
local function layerName(s)
  return string.format("%s (%s, %g mm, %s, %g%%, %g pt)", LAYER_PREFIX, s.pattern, s.spacing_mm, s.color,
                       s.strength, s.line_width)
end

local function currentPage()
  local doc = app.getDocumentStructure()
  return doc.pages[doc.currentPage]
end

local function findOverlay(page)
  for i, layer in ipairs(page.layers) do
    if layer.name:sub(1, #LAYER_PREFIX) == LAYER_PREFIX then return i, layer end
  end
end

-- Whether the selected layer holds nothing but lines drawn by this plugin.
local function onlyOverlayStrokes(page)
  if #app.getTexts("layer") > 0 or #app.getImages("layer") > 0 then return false end
  local function near(a, b) return math.abs(a - b) < 0.1 end
  for _, stroke in ipairs(app.getStrokes("layer")) do
    local x, y = stroke.x, stroke.y
    local horizontal = #x == 2 and near(y[1], y[2]) and near(x[1], 0) and near(x[2], page.pageWidth)
    local vertical = #x == 2 and near(x[1], x[2]) and near(y[1], 0) and near(y[2], page.pageHeight)
    if not (horizontal or vertical) then return false end
  end
  return true
end

local function overlayStrokes(page, s)
  local strokes = {}
  local spacing = s.spacing_mm * POINTS_PER_MM
  local dots = s.pattern == "dots"
  local function add(x1, y1, x2, y2)
    strokes[#strokes + 1] = {
      x = {x1, x2}, y = {y1, y2}, tool = "highlighter", color = colorValue(s.color),
      -- for highlighter strokes this is the opacity of the line
      fill = math.floor(s.strength * 2.55 + 0.5),
      width = dots and s.line_width * 3 or s.line_width,
      -- almost empty dashes with round caps are dots
      lineStyle = dots and string.format("cust: 0.01 %.4f", spacing - 0.01) or "plain",
    }
  end
  for y = spacing, page.pageHeight, spacing do add(0, y, page.pageWidth, y) end
  if s.pattern == "grid" then
    for x = spacing, page.pageWidth, spacing do add(x, 0, x, page.pageHeight) end
  end
  return strokes
end

local function addOverlay(page, s, current)
  app.setCurrentLayer(1)
  app.activateAction("layer-new-below-current")
  app.setCurrentLayerName(layerName(s))
  -- undoing the new layer removes the strokes as well
  app.addStrokes({strokes = overlayStrokes(page, s), allowUndoRedoAction = "none"})
  app.setCurrentLayer(current + 1)
  app.refreshPage()
end

-- Shows the overlay with the given settings, or hides it.
local function setOverlay(s, visible)
  local page = currentPage()
  if #page.layers == 0 then
    app.activateAction("layer-new-above-current")
    page = currentPage()
  end
  local current = math.max(1, page.currentLayer)
  local index, layer = findOverlay(page)
  if not index then
    if visible then addOverlay(page, s, current) end
    return
  end

  -- never leave the overlay selected, or new notes would land on it
  if #page.layers == 1 then
    app.activateAction("layer-new-above-current")
  end
  if current == index then current = index < #page.layers and index + 1 or math.max(1, index - 1) end
  if #page.layers == 1 then current = 2 end

  app.setCurrentLayer(index)
  if visible and layer.name ~= layerName(s) then
    if onlyOverlayStrokes(page) then
      app.activateAction("layer-delete")
      if current > index then current = current - 1 end
      addOverlay(page, s, current)
      return
    end
    app.openDialog("The layer \"" .. LAYER_PREFIX .. "\" of this page also contains notes, so it was not redrawn.",
                   {"OK"})
  end
  app.setLayerVisibility(visible)
  app.setCurrentLayer(current)
end

function initUi()
  local s = loadSettings()
  app.registerUi({menu = "Toggle grid overlay", callback = "toggleOverlay", accelerator = s.toggle_key})
  app.registerUi({menu = "Adjust grid overlay", callback = "adjustOverlay", accelerator = s.settings_key})
  app.registerUi({menu = "Export PDF without grid overlay", callback = "chooseExportFile", accelerator = s.export_key})
end

function toggleOverlay()
  local _, layer = findOverlay(currentPage())
  setOverlay(loadSettings(), not (layer and layer.isVisible))
end

local BUTTONS = {"Pattern", "Denser", "Wider", "Fainter", "Stronger", "Colour", "Close"}

local function showDialog(s)
  app.openDialog(string.format("Pattern: %s\nSpacing: %g mm\nStrength: %g%%\nColour: %s", s.pattern, s.spacing_mm,
                               s.strength, s.color), BUTTONS, "onAdjust")
end

function adjustOverlay()
  local s = loadSettings()
  setOverlay(s, true)
  showDialog(s)
end

function onAdjust(button)
  local s = loadSettings()
  local choice = BUTTONS[button]
  if choice == "Pattern" then
    s.pattern = PATTERNS[indexOf(PATTERNS, s.pattern) % #PATTERNS + 1]
  elseif choice == "Denser" then
    s.spacing_mm = clamp(s.spacing_mm - 1, 2, 50)
  elseif choice == "Wider" then
    s.spacing_mm = clamp(s.spacing_mm + 1, 2, 50)
  elseif choice == "Fainter" then
    s.strength = clamp(s.strength - 5, 5, 100)
  elseif choice == "Stronger" then
    s.strength = clamp(s.strength + 5, 5, 100)
  elseif choice == "Colour" then
    s.color = COLORS[(indexOf(COLORS, s.color) or 0) % #COLORS + 1][1]
  else
    return
  end
  saveSettings(s)
  setOverlay(s, true)
  showDialog(s)
end

function chooseExportFile()
  local doc = app.getDocumentStructure()
  local path = doc.xoppFilename ~= "" and doc.xoppFilename or doc.pdfBackgroundFilename
  path = path ~= "" and path:gsub("%.[^./\\]*$", "") or "Untitled"
  app.fileDialogSave("exportWithoutOverlay", path .. "_annotated.pdf")
end

function exportWithoutOverlay(path)
  if path == "" then return end
  if path:sub(-4):lower() ~= ".pdf" then path = path .. ".pdf" end

  local doc = app.getDocumentStructure()
  local function normalized(p) return p:gsub("\\", "/"):lower() end
  if normalized(path) == normalized(doc.pdfBackgroundFilename) then
    app.openDialog("The PDF that is being annotated cannot be overwritten. Please choose another name.", {"OK"}, "", true)
    return
  end

  local function setVisibility(visible)
    for p, page in ipairs(doc.pages) do
      local index, layer = findOverlay(page)
      if index and layer.isVisible then
        app.setCurrentPage(p)
        app.setCurrentLayer(index)
        app.setLayerVisibility(visible)
        app.setCurrentLayer(page.currentLayer)
      end
    end
    app.setCurrentPage(doc.currentPage)
  end

  setVisibility(false)
  local ok, message = pcall(app.export, {outputFile = path})
  setVisibility(true)
  if not ok then app.openDialog("Export failed: " .. tostring(message), {"OK"}, "", true) end
end

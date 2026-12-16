-- Fast canvas-scoped shortcuts for common tools and page navigation.
--
-- The shortcut option is intentionally different from accelerator: it is handled by the drawing canvas after text
-- editing/input handling, so one-letter shortcuts do not steal characters from a text object.

local toolShortcuts = {
  { menu = "Image (Shift+I)", shortcut = "<Shift>i", tool = app.C.Tool_image },
  { menu = "Text (I)", shortcut = "i", tool = app.C.Tool_text },
  { menu = "Smart Select (V)", shortcut = "v", tool = app.C.Tool_smartSelect },
  { menu = "Pen (P)", shortcut = "p", tool = app.C.Tool_pen },
  { menu = "Eraser (E)", shortcut = "e", tool = app.C.Tool_eraser },
  { menu = "Highlighter (H)", shortcut = "h", tool = app.C.Tool_highlighter },
  { menu = "Laser Pointer (L)", shortcut = "l", tool = app.C.Tool_laserPointerPen },
}

-- Drawing types (as reported by app.getToolInfo) mapped to the action that toggles them.
local shapeActions = {
  line = "tool-draw-line",
  rectangle = "tool-draw-rectangle",
  ellipse = "tool-draw-ellipse",
  arrow = "tool-draw-arrow",
  doubleArrow = "tool-draw-double-arrow",
  drawCoordinateSystem = "tool-draw-coordinate-system",
  strokeRecognizer = "tool-draw-shape-recognizer",
  spline = "tool-draw-spline",
}

function selectTool(tool)
  app.changeActionState("select-tool", tool)
  -- Pen and highlighter keys return to freehand, like the built-in P and H.
  if tool == app.C.Tool_pen or tool == app.C.Tool_highlighter then
    local action = shapeActions[app.getToolInfo("active")["drawingType"]]
    if action then
      app.changeActionState(action, false)
    end
  end
end

function selectDefaultTool()
  app.activateAction("select-default-tool")
end

function nextPage()
  app.activateAction("goto-next")
end

function previousPage()
  app.activateAction("goto-previous")
end

function gotoPage()
  app.activateAction("goto-page")
end

function undo()
  app.activateAction("undo")
end

function redo()
  app.activateAction("redo")
end

function search()
  app.activateAction("search")
end

function initUi()
  for _, entry in ipairs(toolShortcuts) do
    app.registerUi({
      menu = entry.menu,
      callback = "selectTool",
      mode = entry.tool,
      shortcut = entry.shortcut,
    })
  end

  app.registerUi({
    menu = "Next Page (Shift+J)",
    callback = "nextPage",
    shortcut = "<Shift>j",
  })
  app.registerUi({
    menu = "Previous Page (Shift+K)",
    callback = "previousPage",
    shortcut = "<Shift>k",
  })
  app.registerUi({
    menu = "Go to Page (:)",
    callback = "gotoPage",
    shortcut = "colon",
  })
  app.registerUi({
    menu = "Undo (U)",
    callback = "undo",
    shortcut = "u",
  })
  app.registerUi({
    menu = "Redo (Ctrl+R)",
    callback = "redo",
    shortcut = "<Control>r",
  })
  app.registerUi({
    menu = "Search (/)",
    callback = "search",
    shortcut = "slash",
  })
  app.registerUi({
    menu = "Default Tool (Esc)",
    callback = "selectDefaultTool",
    shortcut = "Escape",
  })
end

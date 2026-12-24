# Pen thickness: how it works

How choosing a thickness ("Very fine" … "Very thick") flows through the code, from the toolbar button to the stroke written on the page.

## Diagrams

PlantUML sources are in `pen-thickness/`.

| Diagram | Source | What it shows |
|---|---|---|
| Context | `01-context.puml`| Xournal++ and what surrounds it: user, tablet, GTK3, file system |
| Packages | `02-packages.puml` | Packages involved and their dependencies |
| Classes | `03-classes.puml` | Classes that take part in the flow |
| Activity | `04-activity.puml` | Steps from the click to the drawn stroke |
| Sequence | `05-sequence.puml` | Calls in order for one click plus one stroke |

## Walkthrough

1. **Toolbar items.** `ToolMenuHandler` registers one item per size (`VERY_FINE`, `FINE`, `MEDIUM`, `THICK`, `VERY_THICK`), all bound to `Action::TOOL_SIZE` with the size as target.
2. **Button.** `ToolButton` binds the widget to the GAction `win.tool-size` with `gtk_actionable_set_action_name`.
3. **Action.** `ActionDatabase` holds the `GSimpleAction`s. For `TOOL_SIZE`, `ActionProperties<Action::TOOL_SIZE>::callback` sets the action state and calls `Control::setToolSize(size)`.
4. **Control.** `Control::setToolSize` first checks for a selection. If there is one, it changes the width of the selected strokes and records an undo action (`SizeUndoAction`). Then it calls `ToolHandler::setSize(size)`.
5. **Tool state.** `ToolHandler::setSize` clamps the size, stores it in the selected `Tool` (the `size` field lives in `ToolBase`) and notifies `Control::toolSizeChanged`.
6. **UI refresh.** `Control::toolSizeChanged` updates the action state (buttons and menus) and calls `getCursor()->updateCursor()`. The cursor size also uses `ToolHandler::getThickness()`.
7. **Drawing.** When a stroke is created, `InputHandler::createStroke` (base class of `StrokeHandler`) calls `ToolHandler::getThickness()` and sets `Stroke::setWidth(...)`. `getThickness()` returns `tool->thickness[tool->getSize()]`.

## Default thickness values

Defined in `ToolHandler::initTools`. Each tool has five levels.

| Level | Pen | Eraser | Highlighter |
|---|---|---|---|
| Very fine | 0.42 | 1 | 1 |
| Fine | 0.85 | 2.83 | 2.83 |
| Medium | 1.41 | 8.50 | 8.50 |
| Thick | 2.26 | 12 | 19.84 |
| Very thick | 5.67 | 18 | 30 |

## Persistence

- The chosen size level of each tool is written to the settings file (`ToolHandler::saveState` saves a `size` entry per tool; `Settings` also stores the size of each button configuration).
- The width of each stroke is saved in the `.xopp` file by `SaveHandler` (`width` attribute), so documents do not depend on the level that was active when they were drawn.

## Where to look in the code

| Concept | File |
|---|---|
| Size buttons registered | `src/core/gui/toolbarMenubar/ToolMenuHandler.cpp` |
| Button bound to action | `src/core/gui/toolbarMenubar/ToolButton.cpp` |
| Action database | `src/core/control/actions/ActionDatabase.cpp` |
| `tool-size` callback | `src/core/control/actions/ActionProperties.h` |
| `setToolSize`, `toolSizeChanged` | `src/core/control/Control.cpp` |
| `setSize`, `getThickness`, default values | `src/core/control/ToolHandler.cpp` |
| `size` field | `src/core/control/ToolBase.h` |
| `thickness` array | `src/core/control/Tool.h` |
| Selection resize | `src/core/control/tools/EditSelectionContents.cpp` |
| Undo action | `src/core/undo/SizeUndoAction.h` |
| Stroke creation | `src/core/control/tools/InputHandler.cpp` |
| Cursor update | `src/core/gui/XournalppCursor.cpp` |
| Stroke width saved | `src/core/control/xojfile/SaveHandler.cpp` |
| Settings | `src/core/control/settings/Settings.cpp` |

## Simplifications in the diagrams

- The sequence diagram goes straight from the button to `Control`; in the code the call goes through the GAction and `ActionProperties<Action::TOOL_SIZE>::callback`.
- The selection branch and the refresh (`toolSizeChanged`) appear only in the activity diagram.
- `StrokeHandler` is shown creating the stroke; the width is set in `InputHandler::createStroke`, which `StrokeHandler` inherits.

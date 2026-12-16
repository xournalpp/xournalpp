---
version: 1
slug: "ui-main-ui"
primary_target: "ui/main.ui"
related_targets: []
---

# Main window (Operate)

Scope: GTK4 main window chrome: header bar, tool strip, status line, command palette, shortcut sheet. Mode: Operate.
Task: drive a notebook/PDF annotator from the keyboard; the mouse only places marks.
Constraints: libadwaita native world, SSD respected, all features reachable, e2e suite green.

## Direction contract

THESIS: The canvas owns the window. Every action is reachable by name (Ctrl+K) or by one key, and the chrome reports state. It refuses the category default: a menubar stacked on two icon-wall toolbars plus a control-laden footer.

OWN-WORLD: Stock Adwaita: system font, symbolic icons, flat header bar, raised view background. The system accent color appears only on the active tool and the palette selection. One slim tool strip with no labels. A status line in dim text with tabular numbers.

STORY: The user opens a file and sees the title and the page. They press P, E or T to change tools and 1–0 to change colors, and read the result in the status line. They press Ctrl+K and type "export" to run anything. They press Ctrl+? to learn the keys.

FIRST VIEWPORT: One header bar: undo and redo at the start; the single tool strip (tools | shapes and fill | five sizes) centered; and the palette (Ctrl+K), sidebar (Ctrl+\) and ☰ primary menu (Ctrl+Shift+M, outermost, per the HIG) at the end. The ten swatches float in a compact card at the canvas's left edge. The accent tint marks checked items. The canvas defaults to a white dotted A4-landscape page on the light-grey canvas. Then the full canvas. At the bottom is a 28px status line: the file name (• when modified), the tool, a color dot, the size and a key hint on the left; page, layer and zoom on the right, all clickable.

FORM: seed: none (pinned): the user wrote "Header bar + palette: libadwaita header bar with document title, undo/redo and ☰ menu; menubar hidden (F10 still works); one slim tool strip ... Ctrl+K command palette" and chose "Mostly keyboard + mouse", "Bare-key tool shortcuts", "Shortcut cheat-sheet (Ctrl+?)", "Status line with hints", "Drop toolbar customization UI", "something similar or minimal than my current setting".

FINISH: unreviewed and undocumented is unfinished; this build ends with the finish review, the verdict, DESIGN.md, and every shipping raster carrying its provenance

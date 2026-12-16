"""Fork-specific features (git log upstream/master..master). Behaviour is taken from the commits / README."""
import time

import numpy as np
import numpy.typing as npt

from e2elib import (CANVAS_Y0, CANVAS_Y1, Frame, StrokeSpec, T, count_color, frame_diff, make_gif, make_pdf, region,
                    scenario)

BOX: StrokeSpec = {"pts": [(250, 150), (350, 150), (350, 230), (250, 230), (250, 150)], "color": "#000000ff", "width": 2.0}
DIAG: StrokeSpec = {"pts": [(300 + i * 4, 150 + i * 4) for i in range(0, 51)], "color": "#000000ff", "width": 2.0}


def near(a: float, b: float, tol: float) -> bool:
    return abs(a - b) <= tol


def plugin_start(t: T, pages: int = 1) -> None:
    t.start(plugins=["ToolShortcuts"], pages=pages)
    t.move(*t.pt(400, 300))      # keep the pointer over the canvas so it holds keyboard focus for canvas shortcuts
    time.sleep(0.2)


# ------------------------------------------------------------------ canvas keyboard UX / ToolShortcuts plugin ---
@scenario("fork.toolshortcuts_tools", "fork")
def toolshortcuts_tools(t: T) -> None:
    """Plugin ToolShortcuts: single-key tool shortcuts handled by the canvas (P E H I V L, Esc)."""
    plugin_start(t)
    for key, tool in [("e", "eraser"), ("h", "highlighter"), ("i", "text"), ("p", "pen"), ("v", "select"),
                      ("l", "laser")]:
        t.key(key)
        t.settle(timeout=2, quiet=0.15)
        t.check(t.tool_active(tool), f"'{key}' activates {tool}", "")
    t.key("e")
    t.settle(timeout=2, quiet=0.15)
    t.key("Escape")
    t.settle(timeout=2, quiet=0.15)
    t.check(t.tool_active("pen"), "Esc returns to the default tool (the pen)", "")
    t.snap("after-esc")


@scenario("fork.plugin_menu_lists_toolshortcuts", "fork")
def plugin_menu(t: T) -> None:
    t.start(plugins=["ToolShortcuts"])
    t.combo("ctrl+shift+m")
    t.settle(timeout=2, quiet=0.2)
    for _ in range(6):                  # File, Edit, View, Navigation, Journal, Tools, Plugin
        t.key("Down")
    t.key("Right")
    img = t.settle(timeout=2)
    t.snap("plugin-menu")
    # the submenu has two rows (Plugin Manager, ToolShortcuts >): the second row is at y~312
    row = region(img, 1010, 298, 1150, 326)
    t.check(int((row.sum(axis=2) < 300).sum()) > 60, "Plugin menu lists the enabled ToolShortcuts plugin submenu", "")
    t.key("Escape")
    t.key("Escape")


@scenario("fork.toolshortcuts_do_not_steal_text_input", "fork")
def toolshortcuts_text(t: T) -> None:
    """One-letter shortcuts must not fire while a text object is being edited."""
    plugin_start(t)
    t.tool("text")
    t.click(*t.pt(250, 200))
    t.settle(timeout=2, quiet=0.15)
    t.type("pehivul")
    t.settle(timeout=2, quiet=0.2)
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.texts) == 1 and d.texts[0].text == "pehivul",
            "typing p/e/h/i/v/u/l inside a text box inserts the letters instead of switching tools",
            repr(d.texts[0].text) if d.texts else "no text saved")


@scenario("fork.toolshortcuts_page_nav_undo_redo", "fork")
def toolshortcuts_nav(t: T) -> None:
    plugin_start(t, pages=3)
    t.draw([(300, 200), (500, 200)])               # page 1
    t.move(*t.pt(400, 300))
    t.key("j", ["shift"])                           # Shift+J -> next page
    t.settle()
    t.find_page()
    t.draw([(300, 300), (500, 300)])               # page 2
    t.save()
    t.check(sorted(s.page for s in t.doc().strokes) == [0, 1], "Shift+J moves to the next page (stroke lands on page 2)",
            str(sorted(s.page for s in t.doc().strokes)))
    t.move(*t.pt(400, 400))
    t.key("u")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 1, "'u' undoes the last stroke", f"{len(t.doc().strokes)}")
    before = t.frame()
    t.key("r", ["ctrl"])
    t.settle(timeout=2)
    t.snap("after-ctrl-r")
    t.save()
    n = len(t.doc().strokes)
    t.check(n == 2, "Ctrl+R (plugin) redoes the stroke - it must not open 'Rename Layer'",
            f"strokes={n}; frame changed by {frame_diff(before, t.frame())} px (a dialog is open if large)")
    t.key("Escape")      # close a possible Rename Layer dialog
    t.settle(timeout=2)
    t.move(*t.pt(400, 400))
    t.key("k", ["shift"])
    t.settle()
    t.find_page()
    t.draw([(300, 400), (500, 400)])
    t.save()
    pages = sorted(s.page for s in t.doc().strokes)
    t.check(pages.count(0) == 2, "Shift+K goes back to page 1", f"stroke pages={pages}")


@scenario("fork.goto_page_colon_shortcut", "fork")
def goto_page(t: T) -> None:
    plugin_start(t, pages=3)
    before = t.frame()
    t.key("colon")
    t.settle(timeout=3)
    shown = frame_diff(before, t.frame()) > 8000
    t.snap("goto-dialog")
    t.check(shown, "':' opens the Go to Page dialog")
    if shown:
        t.type("3")
        t.key("Return")
        t.settle(timeout=3, quiet=0.5)
        t.snap("after-enter")
        # Jumping to a different page changes the canvas too. Saving through the main window verifies dismissal.
        t.find_page()
        t.draw([(300, 300), (500, 300)])
        t.check(t.save(), "Enter confirms the Go to Page dialog and lets the main window save")
        t.check([s.page for s in t.doc().strokes] == [2], "jumping to page 3 then drawing lands on page 3",
                str([s.page for s in t.doc().strokes]))


@scenario("fork.laser_pointer_shortcut", "fork")
def laser(t: T) -> None:
    plugin_start(t)
    t.key("l")
    t.settle(timeout=2, quiet=0.15)
    x, y = t.pt(300, 250)
    t.move(x, y)
    t.down()
    for i in range(1, 30):
        t.move(x + i * 8, y + (i % 5))
        time.sleep(0.01)
    time.sleep(0.05)
    img = t.frame()
    t.snap("laser-trail")
    sub = img[CANVAS_Y0:CANVAS_Y1].astype(int)
    reddish = int(((sub[..., 0] > 200) & (sub[..., 1] < 90) & (sub[..., 2] < 90)).sum())
    t.up()
    t.settle()
    t.check(reddish > 80, "laser pointer draws a red trail while dragging", f"red px={reddish}")
    t.save()
    t.check(len(t.doc().strokes) == 0, "laser pointer leaves no stroke in the document", f"{len(t.doc().strokes)}")


@scenario("fork.search_slash_shortcut", "fork")
def search_slash(t: T) -> None:
    plugin_start(t)
    before = t.frame()
    t.key("slash")
    t.settle(timeout=3)
    t.snap("search")
    t.check(frame_diff(before, t.frame()) > 3000, "'/' opens the search bar")


# ------------------------------------------------------------------------------------- drawing interactions ---
@scenario("fork.shift_line_constraint_persists", "fork")
def shift_constraint(t: T) -> None:
    """Holding Shift constrains freehand strokes to a straight H/V line and keeps doing so across strokes."""
    t.start()
    t.mod_down("shift")
    t.draw([(250, 200), (330, 215), (410, 185), (500, 210)], step=4)     # wobbles in y
    t.draw([(250, 320), (330, 335), (410, 305), (500, 330)], step=4)     # 2nd stroke, Shift still held
    t.mod_up("shift")
    t.draw([(250, 420), (330, 440), (410, 400), (500, 430)], step=4)     # free stroke
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 3, "three strokes saved", f"{len(d.strokes)}")
    if len(d.strokes) == 3:
        for i, s in enumerate(d.strokes[:2]):
            ys = [p[1] for p in s.pts]
            xs = [p[0] for p in s.pts]
            flat = (max(ys) - min(ys)) < 1.5 or (max(xs) - min(xs)) < 1.5
            t.check(flat, f"stroke {i + 1} drawn with Shift held is a straight axis-aligned line",
                    f"y-range={max(ys) - min(ys):.1f} x-range={max(xs) - min(xs):.1f}")
        ys = [p[1] for p in d.strokes[2].pts]
        t.check(max(ys) - min(ys) > 15, "the stroke after releasing Shift is free-hand again",
                f"y-range={max(ys) - min(ys):.1f}")
    t.snap("shift-strokes")


@scenario("fork.shift_click_connects_segments", "fork")
def shift_click(t: T) -> None:
    """Shift-click with the pen connects the previous stroke endpoint to the click position."""
    t.start()
    t.draw([(250, 200), (330, 200), (400, 200)])
    t.mod_down("shift")
    t.click(*t.pt(500, 300))
    t.mod_up("shift")
    t.settle()
    t.snap("shift-click")
    t.save()
    d = t.doc()
    seg = [s for s in d.strokes if len(s.pts) >= 2 and near(s.pts[0][0], 400, 4) and near(s.pts[-1][0], 500, 4)]
    t.check(len(d.strokes) == 2 and len(seg) == 1, "Shift+click adds a segment from the last endpoint (400,200) to (500,300)",
            f"strokes={[(round(s.pts[0][0]), round(s.pts[0][1]), round(s.pts[-1][0]), round(s.pts[-1][1])) for s in d.strokes]}")


@scenario("fork.space_pans_canvas", "fork")
def space_pan(t: T) -> None:
    t.page_w = 800
    p = t.fixture("tall.xopp", width=800, height=1400)
    t.launch(p)
    t.park_pointer()
    t.settle()
    first = t.frame()
    t.move(700, 400)
    t.sess.inject("kd space")
    time.sleep(0.1)
    t.drag([(700, 500), (700, 330)], step=5)
    t.sess.inject("ku space")
    t.settle()
    after = t.frame()
    t.snap("space-panned")
    t.check(frame_diff(first, after) > 5000, "holding Space and dragging pans the canvas")
    t.save()
    t.check(len(t.doc().strokes) == 0, "no stroke was drawn while panning with Space", f"{len(t.doc().strokes)}")
    t.find_page()
    t.drag([(500, 300), (600, 300)])
    t.save()
    t.check(len(t.doc().strokes) == 1, "pen works again after releasing Space", f"{len(t.doc().strokes)}")


@scenario("fork.bracket_keys_change_width", "fork")
def bracket_width(t: T) -> None:
    t.start()
    t.tool("pen")
    t.draw([(250, 150), (450, 150)])
    t.move(*t.pt(400, 300))
    t.key("bracketright")
    t.key("bracketright")
    t.settle()
    t.snap("after-bracket")
    t.draw([(250, 250), (450, 250)])
    t.key("bracketleft")
    t.key("bracketleft")
    t.key("bracketleft")
    t.key("bracketleft")
    t.draw([(250, 350), (450, 350)])
    t.save()
    d = t.doc()
    if len(d.strokes) == 3:
        a, b, c = (s.width for s in d.strokes)
        t.check(b > a, "']' increases the pen width preset", f"{a} -> {b}")
        t.check(c < b, "'[' decreases the pen width preset", f"{b} -> {c}")
    else:
        t.check(False, "three strokes saved", f"{len(d.strokes)}")


@scenario("fork.alt_shape_symmetric", "fork")
def alt_symmetric(t: T) -> None:
    t.start()
    t.dropdown("shape", "rect")
    t.draw([(400, 240), (500, 300)], mods=("alt",), step=5)
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "one rectangle saved", f"{len(d.strokes)}")
    if d.strokes:
        x0, y0, x1, y1 = d.strokes[0].bbox
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        t.check(near(cx, 400, 4) and near(cy, 240, 4), "Alt draws the rectangle symmetrically around the start point",
                f"centre=({cx:.0f},{cy:.0f}) bbox={tuple(round(v) for v in d.strokes[0].bbox)}")


# --------------------------------------------------------------------------------------------- selection ---
@scenario("fork.selection_shift_axis_move", "fork")
def shift_move(t: T) -> None:
    """Shift while dragging a selection locks movement to the dominant axis (Shift pressed mid-drag)."""
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    x, y = t.pt(300, 190)
    t.move(x, y)
    t.down()
    for i in range(1, 12):
        t.move(x + i * 6, y + i * 2)       # free drag first (+66, +22)
        time.sleep(0.012)
    t.mod_down("shift")
    time.sleep(0.1)
    for i in range(12, 26):
        t.move(x + i * 6, y + 22 + (i - 11) * 1)   # keep going right, drifting down: locked to horizontal by Shift
        time.sleep(0.012)
    time.sleep(0.1)
    t.up()
    t.mod_up("shift")
    t.settle()
    t.snap("moved")
    t.save()
    d = t.doc()
    if d.strokes:
        x0, y0, _, _ = d.strokes[0].bbox
        t.check(x0 > 250 + 100, "selection moved right", f"x0={x0:.1f}")
        t.check(near(y0, 150, 1.5), "Shift locked the vertical axis to the drag origin (y unchanged)", f"y0={y0:.1f}")
    else:
        t.check(False, "stroke present", "none")


@scenario("fork.selection_shift_axis_move_press_with_shift", "fork")
def shift_move2(t: T) -> None:
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.save()
    d0 = t.doc()
    assert d0.strokes, "stroke present"
    before = (d0.strokes[0].bbox[0], d0.strokes[0].bbox[1])
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    # master (GTK3) semantics: with a single-layer select tool, a press that starts with Shift held
    # extends the selection instead of grabbing it, so the object must not move. Shift pressed
    # mid-drag (fork.selection_shift_axis_move) is what axis-locks a move.
    t.drag([t.pt(300, 190), t.pt(400, 210)], mods=("shift",), step=4)
    t.save()
    d = t.doc()
    x0, y0 = (d.strokes[0].bbox[0], d.strokes[0].bbox[1]) if d.strokes else (-1.0, -1.0)
    t.check(bool(d.strokes) and near(x0, before[0], 1) and near(y0, before[1], 1),
            "Shift held at press extends the selection (master behaviour) instead of moving it",
            f"before={before} after=({x0},{y0})")


@scenario("fork.selection_cursor_states", "fork")
def cursor_states(t: T) -> None:
    """Cursor sprite must differ over the selection body / a resize handle / empty canvas and settle after a drag."""
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)

    def sprite(pt: tuple[float, float]) -> npt.NDArray[np.bool_]:
        x, y = t.pt(*pt)
        t.move(x, y)
        time.sleep(0.15)
        img = t.settle(timeout=2, quiet=0.15)
        patch = img[max(0, y - 14) : y + 22, max(0, x - 14) : x + 22].copy()
        # remove the underlying background influence: use only strongly dark / light outline pixels
        return (patch.sum(axis=2) < 200)

    empty = sprite((650, 400))
    body = sprite((300, 190))
    handle = sprite((351, 231))
    t.snap("hover-handle")
    d_body_empty = int((body ^ empty).sum())
    d_handle_body = int((handle ^ body).sum())
    t.check(d_body_empty > 12, "cursor over the selection differs from the default cursor", f"diff={d_body_empty}")
    t.check(d_handle_body > 12, "cursor over a resize handle differs from the move cursor", f"diff={d_handle_body}")
    # drag the selection and check the cursor is still the "move" cursor when released over the selection
    t.drag([t.pt(300, 190), t.pt(320, 190)], step=5)
    after = sprite((320, 190))
    t.check(int((after ^ body).sum()) <= 12 or int((after ^ empty).sum()) > 12,
            "after a drag ends over the selection the move cursor is restored (not the stale resize/default one)",
            f"vs body={(after ^ body).sum()} vs empty={(after ^ empty).sum()}")
    out = sprite((650, 400))
    t.check(int((out ^ empty).sum()) <= 12, "leaving the selection restores the default cursor", f"diff={(out ^ empty).sum()}")


@scenario("fork.tight_object_selection_bounds", "fork")
def tight_bounds(t: T) -> None:
    """Select Object must hit the stroke geometry, not its (large, empty) bounding box."""
    t.start(strokes=[DIAG])
    t.select_tool("object")
    t.click(*t.pt(480, 170))        # inside bbox (300..500 x 150..350) but ~110pt away from the diagonal
    t.settle(timeout=2, quiet=0.15)
    t.snap("miss-click")
    t.combo("ctrl+x")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 1, "clicking empty space inside the stroke's bbox selects nothing",
            f"strokes left={len(t.doc().strokes)}")
    t.click(*t.pt(400, 250))        # on the stroke
    t.settle(timeout=2, quiet=0.15)
    t.combo("ctrl+x")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 0, "clicking on the stroke selects it", f"strokes left={len(t.doc().strokes)}")


@scenario("fork.rect_select_ignores_empty_bbox_corner", "fork")
def rect_select_tight(t: T) -> None:
    t.start(strokes=[DIAG])
    t.select_tool("rect")
    t.drag([t.pt(440, 140), t.pt(520, 200)], step=5)   # touches only the empty corner of the stroke's bbox
    t.settle()
    t.snap("corner-select")
    t.combo("ctrl+x")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 1, "a rectangle covering only the empty bbox corner does not select the diagonal stroke",
            f"strokes left={len(t.doc().strokes)}")


@scenario("fork.smart_select_modes", "fork")
def smart_select(t: T) -> None:
    """Smart Select: click picks an object, drag on empty space selects a region, drag on object moves it."""
    big: StrokeSpec = {**BOX, "pts": [(250, 150), (450, 150), (450, 260), (250, 260), (250, 150)]}
    small: StrokeSpec = {**BOX, "pts": [(550, 330), (650, 330), (650, 400), (550, 400), (550, 330)], "color": "#ff0000ff"}
    t.start(strokes=[big, small])
    t.tool("select")   # main button = Smart Select
    t.click(*t.pt(290, 150))      # click on the black box's top edge (away from the N resize handle)
    t.settle(timeout=2, quiet=0.15)
    t.snap("clicked")
    t.drag([t.pt(350, 205), t.pt(390, 245)], step=4)       # drag from inside the selection: move by (40, 40)
    t.settle()
    t.save()
    d = t.doc()
    blk = [s for s in d.strokes if s.color.startswith("#000000")]
    t.check(blk and near(blk[0].bbox[0], 290, 6) and near(blk[0].bbox[1], 190, 6),
            "Smart Select: click+drag on an object moves it", f"bbox={blk[0].bbox if blk else None}")
    # region select around the red box then delete via cut
    t.drag([t.pt(520, 300), t.pt(690, 430)], step=6)
    t.settle()
    t.snap("region")
    t.combo("ctrl+x")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 1, "Smart Select: dragging on empty space lassos objects (red box cut)",
            f"strokes left={len(t.doc().strokes)}")


@scenario("fork.selection_arrow_keys_nudge", "fork")
def arrow_nudge(t: T) -> None:
    """Control for the canvas key handler: arrow keys nudge the selection (works => key routing is fine)."""
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.key("Right")
    t.key("Right")
    t.settle()
    t.save()
    d = t.doc()
    t.check(bool(d.strokes) and d.strokes[0].bbox[0] > 250.5, "Right arrow nudges the selected object",
            f"x0={d.strokes[0].bbox[0] if d.strokes else None}")


@scenario("fork.selection_ctrl_equal_resizes", "fork")
def ctrl_equal_resize(t: T) -> None:
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    w_before = t.find_page()
    t.combo("ctrl+equal")
    t.settle()
    t.combo("ctrl+equal")
    t.settle()
    w_after = t.find_page()
    if w_before and w_after and (w_after[2] - w_after[0]) != (w_before[2] - w_before[0]):
        t.note(f"Ctrl+= zoomed the page instead ({w_before[2]-w_before[0]} -> {w_after[2]-w_after[0]} px): the app-level "
               "<Ctrl>equal zoom-in accelerator pre-empts the canvas selection-scaling handler")
    t.snap("grown")
    t.save()
    d = t.doc()
    if d.strokes:
        x0, _, x1, _ = d.strokes[0].bbox
        t.check((x1 - x0) > 105, "Ctrl+= grows the selected object (width 100 -> larger)", f"w={x1 - x0:.1f}")
    # Save finishes the selection on GTK3 too. Select the enlarged object before sending the shrink shortcuts.
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.combo("ctrl+minus")
    t.combo("ctrl+minus")
    t.combo("ctrl+minus")
    t.settle()
    t.save()
    d2 = t.doc()
    if d2.strokes:
        x0, _, x1, _ = d2.strokes[0].bbox
        t.check((x1 - x0) < 100, "Ctrl+- shrinks it again", f"w={x1 - x0:.1f}")


# ------------------------------------------------------------------------------------------------ rich text ---
def type_text(t: T, s: str = "Hello") -> None:
    t.tool("text")
    t.click(*t.pt(250, 200))
    t.settle(timeout=2, quiet=0.15)
    t.type(s)


@scenario("fork.rich_text_styles_saved", "fork")
def rich_text(t: T) -> None:
    t.start()
    type_text(t, "Hello World")
    t.combo("ctrl+a")                 # select all inside the editor
    t.combo("ctrl+u")                 # underline
    t.settle()
    t.snap("underlined")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.texts) == 1, "text saved", f"{len(d.texts)}")
    if d.texts:
        styles = d.texts[0].attrs.get("styles", "")
        t.check(bool(styles), "underline over a selection is stored as a `styles` attribute in the .xopp",
                f"attrs={ {k: v for k, v in d.texts[0].attrs.items() if k not in ('x', 'y')} }")


@scenario("fork.rich_text_partial_bold", "fork")
def rich_bold(t: T) -> None:
    t.start()
    type_text(t, "abcdef")
    # select the last 3 chars: shift+Left x3
    for _ in range(3):
        t.key("Left", ["shift"])
    t.combo("ctrl+b")                 # Bold (the text editor's own key; there is no Bold button any more)
    t.settle()
    t.snap("bold-part")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    if d.texts:
        t.check(bool(d.texts[0].attrs.get("styles")), "bold on a partial selection creates a style run",
                f"attrs={d.texts[0].attrs}")
        t.check(d.texts[0].text == "abcdef", "text content unchanged", repr(d.texts[0].text))
    else:
        t.check(False, "text saved", "none")


@scenario("fork.rich_text_shortcuts_strike_super_sub", "fork")
def rich_shortcuts(t: T) -> None:
    t.start()
    type_text(t, "xyz")
    t.combo("ctrl+a")
    t.combo("ctrl+shift+k")
    t.settle()
    t.combo("ctrl+period")
    t.settle()
    t.snap("strike-super")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    if d.texts:
        t.check(bool(d.texts[0].attrs.get("styles")), "Ctrl+Shift+K / Ctrl+. produce style runs", f"{d.texts[0].attrs}")
    else:
        t.check(False, "text saved", "none")


@scenario("fork.text_font_size_ctrl_equal", "fork")
def text_font_size(t: T) -> None:
    t.start()
    type_text(t, "size")
    t.save()
    s0 = t.doc().texts[0].size if t.doc().texts else 0
    # Save commits the text edit on GTK3 too. Reopen the text box before testing the editing shortcut.
    t.click(*t.pt(255, 205))
    t.settle()
    # A collapsed selection changes the typing font. Select existing text to resize the saved characters.
    t.combo("ctrl+a")
    w_before = t.find_page()
    t.combo("ctrl+equal")
    t.combo("ctrl+equal")
    t.settle()
    w_after = t.find_page()
    if w_before and w_after and (w_after[2] - w_after[0]) != (w_before[2] - w_before[0]):
        t.note("Ctrl+= zoomed the page instead of changing the text font size (app-level zoom accelerator wins)")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    text = d.texts[0] if d.texts else None
    style = text.attrs.get("styles", "").split(":") if text else []
    size = float(style[2]) if len(style) >= 3 else (text.size if text else 0)
    t.check(text and text.text == "size" and size > s0,
            "Ctrl+= while editing text increases the font size of the selected characters", f"{s0} -> {size}")


@scenario("fork.text_undo_history", "fork")
def text_undo(t: T) -> None:
    t.start()
    type_text(t, "one")
    time.sleep(0.6)
    t.type(" two")
    t.settle()
    t.combo("ctrl+z")
    t.settle()
    t.snap("after-undo")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    got = d.texts[0].text if d.texts else None
    t.check(got is not None and got != "one two" and got.startswith("one"),
            "Ctrl+Z inside the text box undoes the latest typing step", repr(got))


@scenario("fork.text_double_click_with_smart_select", "fork")
def smart_text(t: T) -> None:
    """Double-clicking a selected text object with Smart Select enters editing and selects the word."""
    t.start()
    type_text(t, "alpha beta")
    t.key("Escape")
    t.settle()
    t.tool("select")
    t.click(*t.pt(256, 208))
    t.settle(timeout=2, quiet=0.15)
    time.sleep(0.7)      # outside the GTK multi-click window so the next two clicks form a pure double click
    t.click(*t.pt(256, 208), count=2, gap=0.08)
    t.settle(timeout=2, quiet=0.2)
    t.snap("double-click")
    t.type("Z")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    got = d.texts[0].text if d.texts else None
    t.check(got is not None and "Z" in got and got != "alpha beta",
            "double click enters text editing with the word under the pointer selected (typing replaces it)", repr(got))


# ------------------------------------------------------------------------------------------ animated GIF ---
@scenario("fork.animated_gif_plays", "fork")
def gif(t: T) -> None:
    g = t.work / "anim.gif"
    if not make_gif(g, frames=8, size=120):
        t.res.status = "SKIP"
        t.note("ffmpeg could not create the GIF fixture")
        t.res.checks.append({"ok": True, "msg": "skipped", "detail": ""})
        return
    t.start(images=[{"file": g, "x": 300, "y": 150, "w": 240, "h": 240}])
    x0, y0 = t.pt(300, 150)
    x1, y1 = t.pt(540, 390)
    frames: list[Frame] = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < 3.0:
        frames.append(t.sess.fresh_frame()[y0:y1, x0:x1].copy())
    t.snap("gif-frame")
    distinct = len({f.tobytes()[::97] for f in frames})
    t.check(distinct >= 3, "animated GIF shows >= 3 distinct frames within 3 seconds", f"distinct={distinct} of {len(frames)}")
    # selected GIF keeps animating
    t.select_tool("rect")
    t.drag([t.pt(280, 130), t.pt(560, 410)], step=8)
    time.sleep(0.4)
    frames: list[Frame] = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < 2.5:
        frames.append(t.sess.fresh_frame()[y0 + 20 : y1 - 20, x0 + 20 : x1 - 20].copy())
    distinct = len({f.tobytes()[::97] for f in frames})
    t.snap("gif-selected")
    t.check(distinct >= 2, "a selected animated GIF keeps animating", f"distinct={distinct}")
    t.save()
    t.check(len(t.doc().images) == 1, "GIF image element preserved on save", f"{len(t.doc().images)}")


# ---------------------------------------------------------------------------------- PDF annotation toolbar ---
@scenario("fork.pdf_text_selection_floating_toolbar", "fork")
def pdf_toolbar(t: T) -> None:
    pdf = t.work / "sample.pdf"
    make_pdf(pdf, pages=1, texts=["Highlight me please"])
    t.launch(pdf)
    t.park_pointer()
    t.settle(timeout=8)
    time.sleep(1.0)
    img = t.settle(timeout=8)
    r = t.find_page(img)
    t.snap("pdf")
    t.check(r is not None, "PDF page visible")
    if not r:
        return
    sc = (r[2] - r[0] + 1) / 612.0
    # text baseline y=700 (PDF) -> 92pt from top; 40pt font -> glyphs span ~63..92pt
    ty = int(r[1] + 80 * sc)
    t.tool("pdf_text")
    before = t.frame()
    t.drag([(int(r[0] + 74 * sc), ty), (int(r[0] + 420 * sc), ty)], step=6)
    t.settle(timeout=3)
    time.sleep(0.4)
    after = t.settle()
    t.snap("pdf-selection")
    t.check(frame_diff(before, after) > 4000, "dragging over PDF text shows the selection and floating annotation toolbar",
            f"diff={frame_diff(before, after)}")


@scenario("fork.pdf_highlight_swatch_creates_highlight", "fork")
def pdf_highlight(t: T) -> None:
    """Floating PDF toolbar: pick a highlight swatch (pink) -> highlight is created with that colour, tool unchanged."""
    pdf = t.work / "sample.pdf"
    make_pdf(pdf, pages=1, texts=["Highlight me please"])
    t.launch(pdf)
    t.park_pointer()
    t.settle(timeout=8)
    time.sleep(1.0)
    img = t.settle(timeout=8)
    r = t.page(img)
    sc = (r[2] - r[0] + 1) / 612.0
    ty = int(r[1] + 80 * sc)
    t.tool("pdf_text")
    end_x = int(r[0] + 420 * sc)
    t.drag([(int(r[0] + 74 * sc), ty), (end_x, ty)], step=6)
    t.settle(timeout=3)
    time.sleep(0.4)
    t.settle()
    toolbar = t.frame()
    t.snap("floating-toolbar")
    # The popover is anchored at the end of the drag. The page's screen position depends on the window width.
    swatch_x, swatch_y = end_x + 160, ty + 86
    swatch = region(toolbar, swatch_x - 8, swatch_y - 8, swatch_x + 8, swatch_y + 8)
    t.check(count_color(swatch, (244, 149, 185), tol=30) > 100,
            "floating annotation toolbar popover is shown next to the selection", "")
    t.click(swatch_x, swatch_y)
    t.settle(timeout=3)
    time.sleep(0.4)
    img = t.settle()
    t.snap("after-swatch")
    text_area = img[ty - 25 : ty + 30, int(r[0] + 74 * sc) : end_x].astype(int)
    pinkish = int(((text_area[..., 0] > 220) & (text_area[..., 1] < 200) & (text_area[..., 2] > 140)
                   & (text_area[..., 1] > 100)).sum())
    t.check(pinkish > 1500, "clicking the pink swatch highlights the selected text in pink", f"pink px={pinkish}")
    target = t.work / "hl.xopp"
    before = t.frame()
    t.command("save as", settle=False)
    t.wait_for(lambda: frame_diff(before, t.frame()) > 20000, 10, 0.15)
    t.settle(timeout=3, quiet=0.4)
    t.type_path(target)
    t.key("Return")
    ok = t.wait_for(lambda: target.exists() and target.stat().st_size > 50, 10)
    if ok:
        t.doc_path = target
        hl = [s for s in t.doc().strokes if s.tool == "highlighter"]
        t.check(len(hl) >= 1, "a highlighter stroke over the PDF text is saved", f"{[(s.tool, s.color) for s in t.doc().strokes]}")
        if hl:
            rr, gg, bb = (int(hl[0].color[i:i + 2], 16) for i in (1, 3, 5))
            t.check(rr > gg and bb > gg, "saved highlight uses the chosen pink colour", hl[0].color)
    else:
        t.check(False, "document saved", "Save As did not produce a file")


@scenario("fork.smart_select_repeated_text_clicks", "fork")
def smart_text_repeated(t: T) -> None:
    """Repeated Smart Select double-clicks inside an active text editor keep selecting the word under the pointer."""
    t.start()
    type_text(t, "aaaa bbbb cccc")
    t.key("Escape")
    t.settle()
    t.tool("select")
    t.click(*t.pt(256, 208))
    t.settle(timeout=2, quiet=0.15)
    time.sleep(0.7)      # outside the GTK multi-click window so the next two clicks form a pure double click
    t.click(*t.pt(256, 208), count=2, gap=0.08)
    t.settle(timeout=2, quiet=0.2)
    t.type("Z")
    t.settle(timeout=2, quiet=0.2)
    t.snap("first-word-replaced")
    time.sleep(0.7)
    t.click(*t.pt(284, 208), count=2, gap=0.08)
    t.settle(timeout=2, quiet=0.2)
    t.type("Y")
    t.key("Escape")
    t.settle()
    t.snap("second-word-replaced")
    t.save()
    d = t.doc()
    got = d.texts[0].text if d.texts else None
    t.check(got is not None and got.startswith("Z") and "Y" in got and "bbbb" not in got,
            "a second double-click in the active editor selects the next word (expected 'Z Y cccc')", repr(got))

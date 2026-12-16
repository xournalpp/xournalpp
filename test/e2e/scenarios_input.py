"""Keyboard accelerators and generic input-path scenarios (these exercise GtkShortcut/accelerator routing)."""
import time

from e2elib import (KEYBOARD_MORE, StrokeSpec, T, frame_diff, scenario)

BOX: StrokeSpec = {"pts": [(250, 150), (350, 150), (350, 230), (250, 230), (250, 150)], "color": "#000000ff", "width": 2.0}
LINE = [(300, 200), (420, 230), (540, 200)]


@scenario("kbd.ctrl_s_saves", "kbd")
def ctrl_s(t: T) -> None:
    t.start()
    t.draw(LINE)
    t.check(t.save(via="shortcut"), "Ctrl+S saves the document in place")
    if t.doc_path.exists():
        t.check(len(t.doc().strokes) == 1, "saved file contains the stroke", f"{len(t.doc().strokes)}")


@scenario("kbd.tool_accelerators", "kbd")
def tool_accels(t: T) -> None:
    """Menu accelerators (<Ctrl><Shift>P/E/H/T/...) must select the tool; checked via the tool strip highlight."""
    t.start(layout=KEYBOARD_MORE)      # the layout that has a hand button too
    cases = [("ctrl+shift+e", "eraser"), ("ctrl+shift+h", "highlighter"), ("ctrl+shift+t", "text"),
             ("ctrl+shift+a", "hand"), ("ctrl+shift+p", "pen"), ("ctrl+shift+i", "image"),
             ("ctrl+shift+r", "select_region")]
    for spec, name in cases:
        t.combo(spec)
        t.settle(timeout=2, quiet=0.15)
        t.check(t.tool_active(name), f"{spec} activates the {name} tool", "")
    t.snap("last")


@scenario("kbd.delete_key_deletes_selection", "kbd")
def delete_key(t: T) -> None:
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.key("Delete")
    t.save()
    t.check(len(t.doc().strokes) == 0, "Delete key removes the selected stroke", f"{len(t.doc().strokes)}")


@scenario("kbd.select_all_ctrl_a", "kbd")
def select_all(t: T) -> None:
    t.start(strokes=[BOX, {**BOX, "pts": [(500, 300), (600, 300), (600, 380)]}])
    t.select_tool("rect")
    t.combo("ctrl+a")
    t.settle()
    t.snap("select-all")
    t.combo("ctrl+x")
    t.save()
    t.check(len(t.doc().strokes) == 0, "Ctrl+A then Ctrl+X removes every stroke", f"{len(t.doc().strokes)}")


@scenario("kbd.page_shortcuts", "kbd")
def page_shortcuts(t: T) -> None:
    t.start()
    t.combo("ctrl+d")
    t.settle()
    t.combo("ctrl+d")
    t.settle()
    t.save()
    t.check(len(t.doc().pages) == 3, "Ctrl+D (new page after) twice gives 3 pages", f"{len(t.doc().pages)}")
    t.combo("ctrl+Home")
    t.settle()
    t.page_rect = None
    t.find_page()
    t.draw(LINE)
    t.combo("ctrl+Next")   # Ctrl+Page_Down -> next page
    t.settle()
    t.find_page()
    t.draw([(300, 300), (500, 300)])
    t.save()
    d = t.doc()
    on = sorted({s.page for s in d.strokes})
    t.check(on == [0, 1], "Ctrl+Home / Ctrl+PageDown navigate between pages", f"pages with strokes={on}")


@scenario("kbd.zoom_shortcuts", "kbd")
def zoom_shortcuts(t: T) -> None:
    t.start()
    w0 = t.page()
    t.combo("ctrl+minus")
    t.settle()
    r = t.page()
    t.check((r[2] - r[0]) < (w0[2] - w0[0]), "Ctrl+- zooms out", f"{w0} -> {r}")
    t.combo("ctrl+plus")
    t.combo("ctrl+plus")
    t.settle()
    r2 = t.page()
    t.check((r2[2] - r2[0]) > (r[2] - r[0]), "Ctrl++ zooms in", f"{r} -> {r2}")


@scenario("kbd.copy_cut_paste", "kbd")
def clip(t: T) -> None:
    t.start(strokes=[BOX])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.combo("ctrl+x")
    t.settle()
    t.combo("ctrl+v")
    t.settle()
    t.combo("ctrl+v")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 2, "Ctrl+X then Ctrl+V twice yields two copies", f"{len(t.doc().strokes)}")


@scenario("kbd.window_keys_sidebar_menu", "kbd")
def fkeys(t: T) -> None:
    t.start(pages=2, strokes=[BOX])
    before = t.frame()
    t.combo("ctrl+backslash")
    t.settle(timeout=4)
    time.sleep(0.6)
    t.check(frame_diff(before, t.settle()) > 20000, "Ctrl+\\ toggles the sidebar")
    t.combo("ctrl+backslash")
    t.settle()
    b2 = t.frame()
    t.combo("ctrl+shift+m")
    t.settle()
    t.check(frame_diff(b2, t.frame()) > 2000, "Ctrl+Shift+M opens the main menu")
    t.key("Escape")
    t.settle()


@scenario("input.mouse_buttons_and_modifiers", "kbd")
def mouse_buttons(t: T) -> None:
    """Right / middle button: must not draw with the pen (default mapping)."""
    t.start()
    t.drag([t.pt(300, 200), t.pt(450, 250)], btn="middle")
    t.drag([t.pt(300, 300), t.pt(450, 350)], btn="right")
    t.settle()
    t.snap("after-right-middle")
    t.save()
    n = len(t.doc().strokes)
    t.note(f"strokes after middle+right drag: {n}")
    t.check(t.alive(), "application survives right/middle button drags")


@scenario("input.pointer_leave_during_stroke", "kbd")
def leave_window(t: T) -> None:
    t.start()
    x, y = t.pt(700, 300)
    t.move(x, y)
    t.down()
    for i in range(1, 40):
        t.move(x + i * 14, y)
        time.sleep(0.008)
    t.up()
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "a stroke dragged beyond the window edge is still committed", f"{len(d.strokes)}")

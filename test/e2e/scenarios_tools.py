"""Drawing / editing tool scenarios: pen, highlighter, eraser, shapes, text, selection, clipboard, undo/redo."""
import time
from collections.abc import Sequence

import numpy as np

from e2elib import (Doc, StrokeSpec, T, count_color, region, scenario)

PEN_LINE = [(300, 200), (420, 230), (540, 200), (660, 260)]   # page pt coordinates (page is 800x480 at 1:1)


def hexrgb(c: str) -> tuple[int, int, int]:
    return int(c[1:3], 16), int(c[3:5], 16), int(c[5:7], 16)


def near(a: float, b: float, tol: float) -> bool:
    return abs(a - b) <= tol


# --------------------------------------------------------------------------------------------------------------
@scenario("pen.stroke_saved", "tools")
def pen_stroke_saved(t: T) -> None:
    t.start()
    t.snap("blank")
    t.draw(PEN_LINE)
    t.snap("after-stroke")
    ok = t.save()
    t.check(ok, "Ctrl+S writes the document")
    d = t.doc()
    t.check(len(d.strokes) == 1, "exactly one stroke saved", f"strokes={len(d.strokes)}")
    if d.strokes:
        s = d.strokes[0]
        t.check(s.tool == "pen", "stroke tool is pen", s.tool)
        x0, y0, x1, y1 = s.bbox
        t.check(near(x0, 300, 4) and near(x1, 660, 4) and near(y0, 200, 4) and near(y1, 260, 4),
                "stroke bbox matches the dragged path (within 4pt)", f"bbox={tuple(round(v) for v in s.bbox)}")
        t.check(near(s.pts[0][0], 300, 3) and near(s.pts[0][1], 200, 3), "first point at the press position",
                str(s.pts[0]))
        t.check(near(s.pts[-1][0], 660, 3) and near(s.pts[-1][1], 260, 3), "last point at the release position",
                str(s.pts[-1]))
    # pixels: the stroke colour is visible on screen at the middle of the first segment
    img = t.frame()
    mx, my = t.pt(360, 215)
    patch = region(img, mx - 4, my - 6, mx + 4, my + 6)
    t.check(int((patch.sum(axis=2) < 600).sum()) > 3, "stroke pixels rendered on canvas", "")


@scenario("pen.point_density", "tools")
def pen_point_density(t: T) -> None:
    """A slow drag with ~1 event per 3px must be recorded densely (regression guard for dropped GdkEvents)."""
    t.start()
    n = t.draw([(200, 240), (600, 240)], step=2.5, delay=0.008)
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "one stroke saved", f"strokes={len(d.strokes)}")
    if d.strokes:
        got = len(d.strokes[0].pts)
        t.check(got >= 0.4 * n, f"at least 40% of the {n} injected motion samples are in the stroke",
                f"saved points={got}, injected samples={n}")
        t.check(got >= 20, "stroke has >= 20 points", f"points={got}")
    t.snap("density")


@scenario("pen.color_and_width", "tools")
def pen_color_width(t: T) -> None:
    t.start()
    t.tool("pen")
    t.swatch("red")
    t.tb("size_thick")
    t.draw([(250, 150), (450, 150)])
    t.swatch("black")
    t.tb("size_fine")
    t.draw([(250, 250), (450, 250)])
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 2, "two strokes saved", f"{len(d.strokes)}")
    if len(d.strokes) == 2:
        a, b = d.strokes
        t.check(hexrgb(a.color)[0] > 200 and hexrgb(a.color)[1] < 80, "first stroke is red", a.color)
        t.check(hexrgb(b.color) == (0, 0, 0), "second stroke is black", b.color)
        t.check(a.width > b.width * 2, "thick stroke at least 2x wider than fine", f"{a.width} vs {b.width}")
    t.snap("two-strokes")


@scenario("highlighter.stroke", "tools")
def highlighter_stroke(t: T) -> None:
    t.start()
    t.tool("highlighter")
    t.draw([(250, 200), (550, 200)])
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "one highlighter stroke saved", f"{len(d.strokes)}")
    if d.strokes:
        s = d.strokes[0]
        t.check(s.tool == "highlighter", "tool is highlighter", s.tool)
        t.check(len(s.color) == 9 and int(s.color[7:9], 16) < 255, "highlighter colour is translucent", s.color)
        t.check(s.width >= 4, "highlighter is wider than a pen", f"{s.width}")
    t.snap("highlighter")


@scenario("eraser.standard", "tools")
def eraser_standard(t: T) -> None:
    line: StrokeSpec = {"pts": [(200 + i * 4, 240) for i in range(0, 101)], "color": "#000000ff", "width": 2.0}
    t.start(strokes=[line])
    t.tool("eraser")
    t.drag([t.pt(395, 220), t.pt(395, 260)], step=3)  # cross the middle of the stroke
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 2, "standard eraser splits the stroke in two", f"strokes={len(d.strokes)}")
    for s in d.strokes:
        x0, _, x1, _ = s.bbox
        t.check(x1 < 392 or x0 > 398, "no remaining stroke covers the erased spot", f"x=[{x0:.0f},{x1:.0f}]")
    t.snap("erased")


@scenario("eraser.delete_stroke", "tools")
def eraser_delete(t: T) -> None:
    s1: StrokeSpec = {"pts": [(200 + i * 4, 200) for i in range(0, 51)], "color": "#000000ff", "width": 2.0}
    s2: StrokeSpec = {"pts": [(200 + i * 4, 320) for i in range(0, 51)], "color": "#000000ff", "width": 2.0}
    t.start(strokes=[s1, s2])
    t.dropdown("eraser", "delete")
    t.tool("eraser")
    t.drag([t.pt(300, 180), t.pt(300, 215)], step=3)
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "delete-stroke eraser removes the whole touched stroke only", f"{len(d.strokes)}")
    if d.strokes:
        t.check(near(d.strokes[0].bbox[1], 320, 2), "the untouched stroke remains", str(d.strokes[0].bbox))
    t.snap("deleted")


@scenario("eraser.whiteout", "tools")
def eraser_whiteout(t: T) -> None:
    line: StrokeSpec = {"pts": [(200 + i * 4, 240) for i in range(0, 101)], "color": "#000000ff", "width": 2.0}
    t.start(strokes=[line])
    t.dropdown("eraser", "whiteout")
    t.tool("eraser")
    t.drag([t.pt(395, 220), t.pt(395, 260)], step=3)
    t.save()
    d = t.doc()
    t.check(len(d.strokes) >= 2, "whiteout eraser adds an eraser stroke over the original",
            f"strokes={len(d.strokes)} tools={[s.tool for s in d.strokes]}")
    mx, my = t.pt(395, 240)
    img = t.frame()
    patch = region(img, mx - 1, my - 1, mx + 2, my + 2)
    t.check(int(patch.min()) > 230, "area under the whiteout is white on screen", str(int(patch.min())))
    t.snap("whiteout")


# --------------------------------------------------------------------------------------------------------------
def shape_case(t: T, kind: str, drag: Sequence[tuple[float, float]], mods: Sequence[str] = ()) -> Doc:
    t.start()
    t.dropdown("shape", kind)
    t.draw(drag, mods=mods, step=5)
    t.save()
    return t.doc()


@scenario("shape.rectangle", "tools")
def shape_rect(t: T) -> None:
    d = shape_case(t, "rect", [(250, 150), (450, 300)])
    t.check(len(d.strokes) == 1, "rectangle saved as a single stroke", f"{len(d.strokes)}")
    if d.strokes:
        s = d.strokes[0]
        x0, y0, x1, y1 = s.bbox
        t.check(near(x0, 250, 4) and near(y0, 150, 4) and near(x1, 450, 4) and near(y1, 300, 4),
                "rectangle bbox equals the drag corners", f"{tuple(round(v) for v in s.bbox)}")
        t.check(len(s.pts) <= 6, "rectangle has <= 6 vertices (not freehand)", f"{len(s.pts)}")
    t.snap("rect")


@scenario("shape.rectangle_shift_square", "tools")
def shape_rect_shift(t: T) -> None:
    d = shape_case(t, "rect", [(250, 150), (500, 250)], mods=("shift",))
    t.check(len(d.strokes) == 1, "one stroke saved", f"{len(d.strokes)}")
    if d.strokes:
        x0, y0, x1, y1 = d.strokes[0].bbox
        t.check(near(x1 - x0, y1 - y0, 3), "Shift constrains the rectangle to a square",
                f"w={x1 - x0:.0f} h={y1 - y0:.0f}")
    t.snap("square")


@scenario("shape.ellipse", "tools")
def shape_ellipse(t: T) -> None:
    d = shape_case(t, "ellipse", [(250, 150), (500, 300)])
    t.check(len(d.strokes) == 1, "one ellipse stroke saved", f"{len(d.strokes)}")
    if d.strokes:
        s = d.strokes[0]
        x0, y0, x1, y1 = s.bbox
        t.check(near(x1 - x0, 250, 6) and near(y1 - y0, 150, 6), "ellipse bbox matches the drag",
                f"w={x1 - x0:.0f} h={y1 - y0:.0f}")
        t.check(len(s.pts) >= 12, "ellipse is a polyline with many points", f"{len(s.pts)}")
    t.snap("ellipse")


@scenario("shape.line", "tools")
def shape_line(t: T) -> None:
    d = shape_case(t, "line", [(250, 150), (500, 300)])
    t.check(len(d.strokes) == 1, "one line stroke saved", f"{len(d.strokes)}")
    if d.strokes:
        s = d.strokes[0]
        t.check(len(s.pts) == 2, "line has exactly two points", f"{len(s.pts)}")
        if len(s.pts) == 2:
            # rotation snapping (on by default) may nudge the release point onto a 15-degree step
            t.check(near(s.pts[0][0], 250, 3) and near(s.pts[0][1], 150, 3) and near(s.pts[1][0], 500, 8)
                    and near(s.pts[1][1], 300, 8), "line starts at the press point and ends near the release point",
                    str(s.pts))
    t.snap("line")


@scenario("shape.line_shift_45deg", "tools")
def shape_line_shift(t: T) -> None:
    d = shape_case(t, "line", [(250, 150), (500, 230)], mods=("shift",))
    t.check(len(d.strokes) == 1, "one line stroke saved", f"{len(d.strokes)}")
    if d.strokes and len(d.strokes[0].pts) >= 2:
        (xa, ya), (xb, yb) = d.strokes[0].pts[0], d.strokes[0].pts[-1]
        dx, dy = abs(xb - xa), abs(yb - ya)
        ok = near(dy, 0, 3) or near(dx, dy, 3) or near(dx, 0, 3)
        t.check(ok, "Shift snaps the line to a multiple of 45 degrees", f"dx={dx:.0f} dy={dy:.0f}")
    t.snap("line-shift")


@scenario("shape.arrow", "tools")
def shape_arrow(t: T) -> None:
    d = shape_case(t, "arrow", [(250, 150), (500, 300)])
    t.check(len(d.strokes) >= 1, "arrow saved", f"{len(d.strokes)}")
    if d.strokes:
        x0, _, x1, y1 = d.strokes[0].bbox
        t.check(x1 >= 495 and y1 >= 295 and x0 <= 255, "arrow spans the dragged line (tip at release point)",
                f"bbox={tuple(round(v) for v in d.strokes[0].bbox)}")
        t.check(len(d.strokes[0].pts) >= 4, "arrow has head vertices", f"{len(d.strokes[0].pts)}")
    t.snap("arrow")


@scenario("shape.escape_cancels", "tools")
def shape_escape_cancel(t: T) -> None:
    """Fork: Esc during a shape drag cancels without creating an object."""
    t.start()
    t.dropdown("shape", "rect")
    x, y = t.pt(250, 150)
    t.move(x, y)
    t.down()
    for i in range(1, 15):
        t.move(x + i * 12, y + i * 8)
        time.sleep(0.01)
    t.settle(timeout=1, quiet=0.1)
    t.snap("preview")
    t.key("Escape")
    t.up()
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 0, "Esc during a shape drag creates no stroke", f"{len(d.strokes)}")


# --------------------------------------------------------------------------------------------------------------
@scenario("text.type_and_save", "tools")
def text_type(t: T) -> None:
    t.start()
    t.tool("text")
    x, y = t.pt(250, 200)
    t.click(x, y)
    t.settle(timeout=2, quiet=0.15)
    t.type("Hello E2E")
    t.settle(timeout=2, quiet=0.2)
    t.snap("typed")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.texts) == 1, "one text element saved", f"{len(d.texts)}")
    if d.texts:
        t.check(d.texts[0].text == "Hello E2E", "saved text equals the typed text", repr(d.texts[0].text))
        t.check(near(d.texts[0].x, 250, 6), "text positioned where the click happened", f"x={d.texts[0].x}")


@scenario("text.edit_and_delete", "tools")
def text_edit(t: T) -> None:
    t.start()
    t.tool("text")
    x, y = t.pt(250, 200)
    t.click(x, y)
    t.type("Hello")
    t.key("Escape")
    t.settle()
    # edit again: click into the text, move to end, append, backspace
    t.click(x + 8, y + 8)
    t.settle(timeout=2, quiet=0.15)
    t.key("End")
    t.type(" World")
    t.key("BackSpace")
    t.key("BackSpace")
    t.key("Escape")
    t.settle()
    t.save()
    d = t.doc()
    t.check(len(d.texts) == 1, "still exactly one text element after editing", f"{len(d.texts)}")
    if d.texts:
        t.check(d.texts[0].text == "Hello Wor", "edit (append + 2x BackSpace) is reflected", repr(d.texts[0].text))
    t.snap("edited")
    # delete the text with Select + Delete
    t.select_tool("rect")
    t.drag([t.pt(230, 170), t.pt(420, 240)], step=5)
    t.key("Delete")
    t.save()
    d = t.doc()
    t.check(len(d.texts) == 0, "selecting the text and pressing Delete removes it", f"{len(d.texts)}")


# --------------------------------------------------------------------------------------------------------------
def two_boxes() -> list[StrokeSpec]:
    a: StrokeSpec = {"pts": [(250, 150), (350, 150), (350, 230), (250, 230), (250, 150)], "color": "#000000ff", "width": 2.0}
    b: StrokeSpec = {"pts": [(500, 300), (600, 300), (600, 380), (500, 380), (500, 300)], "color": "#ff0000ff", "width": 2.0}
    return [a, b]


@scenario("select.rect_move", "tools")
def select_rect_move(t: T) -> None:
    t.start(strokes=two_boxes())
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.snap("selected")
    # drag the selection by 100pt right and 60pt down
    t.drag([t.pt(300, 190), t.pt(400, 250)], step=5)
    t.snap("moved")
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 2, "two strokes still present", f"{len(d.strokes)}")
    moved = [s for s in d.strokes if s.color.startswith("#000000")]
    other = [s for s in d.strokes if s.color.startswith("#ff0000")]
    if moved and other:
        x0, y0, _, _ = moved[0].bbox
        t.check(near(x0, 350, 5) and near(y0, 210, 5), "selected box moved by (+100, +60)",
                f"bbox={tuple(round(v) for v in moved[0].bbox)}")
        t.check(near(other[0].bbox[0], 500, 2), "unselected box did not move", str(other[0].bbox))


@scenario("select.delete", "tools")
def select_delete(t: T) -> None:
    t.start(strokes=two_boxes())
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.key("Delete")
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1, "Delete removes the selected stroke", f"{len(d.strokes)}")
    t.snap("deleted")


@scenario("select.lasso_region", "tools")
def select_lasso(t: T) -> None:
    t.start(strokes=two_boxes())
    t.select_tool("region")
    # lasso around the red box
    pts = [(470, 270), (640, 270), (640, 410), (470, 410), (470, 270)]
    t.drag([t.pt(x, y) for x, y in pts], step=6)
    t.snap("lasso")
    t.key("Delete")
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1 and d.strokes[0].color.startswith("#000000"),
            "lasso selected only the red box which Delete removed", f"{[s.color for s in d.strokes]}")


@scenario("select.object_click", "tools")
def select_object(t: T) -> None:
    t.start(strokes=two_boxes())
    t.select_tool("object")
    t.click(*t.pt(300, 150))   # click on the top edge of the black box
    t.settle(timeout=2, quiet=0.15)
    t.snap("object-selected")
    t.key("Delete")
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 1 and d.strokes[0].color.startswith("#ff0000"),
            "select-object by click picks the clicked stroke only", f"{[s.color for s in d.strokes]}")


def stack_order(t: T) -> list[str]:
    """Stroke colours of the saved document, bottom to top. Saving finalizes (and so clears) the selection."""
    t.save()
    return [s.color[:7] for s in t.doc().strokes]


@scenario("select.arrange_shortcuts", "tools")
def select_arrange_shortcuts(t: T) -> None:
    """Ctrl+] / Ctrl+[ move the selection one step up or down the stack; Ctrl+Shift+] / Ctrl+Shift+[ go all the way."""
    black: StrokeSpec = {"pts": [(250, 150), (450, 150), (450, 330), (250, 330), (250, 150)],
                         "color": "#000000ff", "width": 2.0}
    red: StrokeSpec = {"pts": [(300, 200), (500, 200), (500, 380), (300, 380), (300, 200)],
                       "color": "#ff0000ff", "width": 2.0}
    blue: StrokeSpec = {"pts": [(350, 250), (550, 250), (550, 430), (350, 430), (350, 250)],
                        "color": "#0000ffff", "width": 2.0}
    t.start(strokes=[black, red, blue])
    t.select_tool("object")

    def pick_black() -> None:
        t.click(*t.pt(260, 150))   # the black box's top edge: no other box covers it, whatever the stacking
        t.settle(timeout=2, quiet=0.15)

    def arrange(key: str, mods: list[str]) -> list[str]:
        pick_black()
        t.key(key, mods)
        t.settle(timeout=2, quiet=0.15)
        return stack_order(t)

    order = stack_order(t)
    t.check(order == ["#000000", "#ff0000", "#0000ff"], "fixture stacks black, red, blue (bottom to top)", str(order))
    pick_black()
    t.snap("black-selected")
    t.key("Escape")
    order = arrange("bracketright", ["ctrl"])
    t.check(order == ["#ff0000", "#000000", "#0000ff"], "Ctrl+] brings the selection forward by one", str(order))
    order = arrange("braceright", ["ctrl"])
    t.check(order == ["#ff0000", "#0000ff", "#000000"], "Ctrl+Shift+] brings the selection to the front", str(order))
    order = arrange("bracketleft", ["ctrl"])
    t.check(order == ["#ff0000", "#000000", "#0000ff"], "Ctrl+[ sends the selection backward by one", str(order))
    order = arrange("braceleft", ["ctrl"])
    t.check(order == ["#000000", "#ff0000", "#0000ff"], "Ctrl+Shift+[ sends the selection to the back", str(order))


@scenario("tools.pick_color", "tools")
def tools_pick_color(t: T) -> None:
    """C arms the eyedropper: the next click on the page sets the pen color to what is rendered there."""
    red: StrokeSpec = {"pts": [(200, 200), (500, 200)], "color": "#ff0000ff", "width": 24.0}
    t.start(strokes=[red])
    t.tool("pen")
    t.key("c")
    t.settle(timeout=2, quiet=0.15)
    before = t.frame()
    t.move(*t.pt(350, 200))
    t.settle(timeout=2, quiet=0.15)
    t.snap("magnifier")
    # the magnifier shows the red under the pointer (a block of 121 px across, drawn next to the pointer)
    px, py = t.pt(350, 200)
    loupe = region(t.frame(), px + 22, py + 22, px + 150, py + 190)
    t.check(count_color(loupe, (255, 0, 0), tol=40) > 4000, "the magnifier shows the pixel colors around the pointer",
            str(count_color(loupe, (255, 0, 0), tol=40)))
    t.check(count_color(before, (255, 0, 0), tol=40) < count_color(t.frame(), (255, 0, 0), tol=40),
            "the magnifier adds red on screen")
    t.click(*t.pt(350, 200))
    t.settle(timeout=2, quiet=0.15)
    t.drag([t.pt(200, 400), t.pt(500, 400)], step=10)

    # Esc cancels: the click draws normally with the (red) pen instead of picking the white page
    t.settle(timeout=2, quiet=0.15)
    t.key("c")
    t.settle(timeout=2, quiet=0.15)
    t.key("Escape")
    t.settle(timeout=2, quiet=0.15)
    t.drag([t.pt(200, 300), t.pt(500, 300)], step=10)
    t.save()
    colors = [s.color[:7].lower() for s in t.doc().strokes]
    t.check(colors == ["#ff0000"] * 3, "picked red is used, and Esc cancels the eyedropper",
            str([(round(s.bbox[1]), s.color) for s in t.doc().strokes]))


@scenario("view.presentation_chrome_and_wheel", "tools")
def view_presentation(t: T) -> None:
    """Presentation mode shows only the page (no header, palette or status line) and the wheel flips pages."""
    red: StrokeSpec = {"pts": [(100, 100), (500, 100), (500, 460), (100, 460)], "color": "#ff0000ff", "width": 40.0, "page": 0}
    blue: StrokeSpec = {"pts": [(100, 20), (500, 20), (500, 100)], "color": "#0000ffff", "width": 40.0, "page": 1}
    t.start(pages=2, strokes=[red, blue])
    t.command("presentation mode")
    t.settle(timeout=3, quiet=0.3)
    t.snap("presentation")
    img = t.frame()
    def white_share(x0: int, y0: int, x1: int, y1: int) -> float:
        r = region(img, x0, y0, x1, y1).astype(int)
        return float(((r > 250).all(axis=2)).mean())

    t.check(white_share(900, 20, 1150, 45) > 0.95, "the page reaches the top: no header bar", "")
    t.check(white_share(900, 692, 1150, 702) > 0.95, "the page reaches the bottom: no status line", "")
    left = region(img, 8, 60, 48, 680).reshape(-1, 3)
    t.check(int(left.std(axis=0).max()) < 6, "no floating palette on the left", "")

    def dominant() -> str:
        f = t.frame()
        r, b = count_color(f, (255, 0, 0), tol=60), count_color(f, (0, 0, 255), tol=60)
        return "red" if r > b and r > 500 else "blue" if b > r and b > 500 else "none"

    # A page reaching the window edge must not be followed by the neighbour's edge: the strip below page one stays the
    # canvas background (a darker grey than the page) on a page-height window, so look for blue-free, page-free rows
    t.check(count_color(t.frame(), (0, 0, 255), tol=60) < 500, "page two is not drawn next to page one", "")
    t.check(dominant() == "red", "presentation starts on page one", dominant())

    def gaps() -> tuple[int, int]:
        f = t.frame()
        rows = np.nonzero((f[:, 1000].astype(int) > 250).all(axis=1))[0]
        return int(rows[0]), int(f.shape[0] - 1 - rows[-1])

    top, bottom = gaps()
    t.check(abs(top - bottom) <= 2, "page one is vertically centered", f"top={top} bottom={bottom}")
    t.scroll(dy=1)
    t.settle(timeout=2, quiet=0.3)
    t.check(dominant() == "blue", "wheel down flips to page two", dominant())
    top, bottom = gaps()
    t.check(abs(top - bottom) <= 2, "page two is vertically centered too", f"top={top} bottom={bottom}")
    t.scroll(dy=-1)
    t.settle(timeout=2, quiet=0.3)
    t.check(dominant() == "red", "wheel up flips back to page one", dominant())
    top, bottom = gaps()
    t.check(abs(top - bottom) <= 2, "page one stays centered after coming back", f"top={top} bottom={bottom}")


@scenario("tools.pick_color_alt", "tools")
def tools_pick_color_alt(t: T) -> None:
    """Holding Alt turns the pen into the eyedropper (Photoshop style); releasing it gives the pen back."""
    red: StrokeSpec = {"pts": [(200, 200), (500, 200)], "color": "#ff0000ff", "width": 24.0}
    t.start(strokes=[red])
    t.tool("pen")
    t.mod_down("alt")
    t.settle(timeout=2, quiet=0.15)
    t.click(*t.pt(350, 200))
    t.settle(timeout=2, quiet=0.15)
    t.mod_up("alt")
    t.settle(timeout=2, quiet=0.15)
    t.drag([t.pt(200, 400), t.pt(500, 400)], step=10)
    t.save()
    colors = [s.color[:7].lower() for s in t.doc().strokes]
    t.check(colors == ["#ff0000", "#ff0000"], "Alt+click picked red, then the pen drew with it", str(colors))


@scenario("select.resize_handle", "tools")
def select_resize(t: T) -> None:
    t.start(strokes=[two_boxes()[0]])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.snap("selected")
    # bottom-right handle of the selection sits at the bbox corner (350,230)
    t.drag([t.pt(352, 232), t.pt(452, 332)], step=5)
    t.snap("resized")
    t.save()
    d = t.doc()
    if d.strokes:
        x0, y0, x1, y1 = d.strokes[0].bbox
        t.check((x1 - x0) > 150, "dragging the corner handle enlarged the stroke width (100 -> ~200)",
                f"w={x1 - x0:.0f} h={y1 - y0:.0f}")
    else:
        t.check(False, "stroke still present after resize", "no strokes")


@scenario("edit.copy_paste", "tools")
def copy_paste(t: T) -> None:
    t.start(strokes=[two_boxes()[0]])
    t.select_tool("rect")
    t.drag([t.pt(230, 130), t.pt(380, 250)], step=5)
    t.combo("ctrl+c")
    time.sleep(0.2)
    t.combo("ctrl+v")
    t.settle(timeout=2, quiet=0.2)
    t.snap("pasted")
    t.save()
    d = t.doc()
    t.check(len(d.strokes) == 2, "Ctrl+C / Ctrl+V duplicates the selected stroke", f"{len(d.strokes)}")


@scenario("edit.undo_redo", "tools")
def undo_redo(t: T) -> None:
    t.start()
    t.draw(PEN_LINE)
    t.draw([(300, 300), (600, 300)])
    t.combo("ctrl+z")
    t.settle()
    t.snap("undone-1")
    t.save()
    t.check(len(t.doc().strokes) == 1, "Ctrl+Z removes the last stroke", f"{len(t.doc().strokes)}")
    t.combo("ctrl+shift+z")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 2, "Ctrl+Shift+Z restores it", f"{len(t.doc().strokes)}")
    t.tb("undo")
    t.tb("undo")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 0, "two header bar Undo clicks remove both strokes", f"{len(t.doc().strokes)}")
    t.tb("redo")
    t.settle()
    t.save()
    t.check(len(t.doc().strokes) == 1, "header bar Redo click restores one", f"{len(t.doc().strokes)}")

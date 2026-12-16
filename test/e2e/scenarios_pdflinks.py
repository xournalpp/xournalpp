"""Links in a PDF background: hover feedback, following them, and coming back.

The fixture PDF has three pages. Page 1 has an internal link over its red block (to page 3) and a URI link over its
title. URIs use a test-only scheme whose handler (registered in the isolated XDG dirs) records the opened URI.
"""
import time
from pathlib import Path

from e2elib import CANVAS_X0, HEADER_BOTTOM, Frame, T, frame_diff, make_pdf, scenario

PAGE_W, PAGE_H = 612, 792
INTERNAL = (172, 232)      # centre of the red block of page 1 (page coordinates, top-left origin)
URI_SPOT = (200, 77)       # on the title of page 1
URI = "xoppe2e://hit/one"
TEXTS = ["FIRST", "second page", "THE LAST PAGE OF IT ALL"]
CANVAS = (slice(90, 600), slice(60, 1260))   # rows, cols: canvas without header and the toast area


def link_doc(t: T) -> Path:
    pdf = t.work / "links.pdf"
    make_pdf(pdf, pages=3, texts=TEXTS,
             links=[(0, (72, 500, 272, 620), 2), (0, (72, 690, 400, 740), URI)])
    return pdf


def register_uri_handler(t: T) -> Path:
    """A desktop entry for the xoppe2e: scheme that writes the URI it was given to a file."""
    out = t.work / "opened-uri.txt"
    apps = t.xdg / "data" / "applications"
    apps.mkdir(parents=True, exist_ok=True)
    (apps / "xoppe2e.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=xopp e2e uri\n"
        f"Exec=sh -c 'printf %s \"$1\" > {out}' sh %u\n"
        "MimeType=x-scheme-handler/xoppe2e;\nNoDisplay=true\n")
    cfg = t.xdg / "config"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "mimeapps.list").write_text("[Default Applications]\nx-scheme-handler/xoppe2e=xoppe2e.desktop\n")
    return out


def start(t: T) -> Frame:
    pdf = link_doc(t)
    t.start(width=PAGE_W, height=PAGE_H, pages=3, pdf=pdf)
    time.sleep(0.8)
    img = t.settle(timeout=8)
    locate_page(t, img)
    return img


def locate_page(t: T, img: Frame) -> None:
    """The page is taller than the window, so find it by its red selection border (100% zoom: 1 px == 1 pt)."""
    def red(px: Frame) -> bool:
        return px[0] > 180 and px[1] < 80 and px[2] < 80
    row = img[400]
    x0 = next(x for x in range(CANVAS_X0, img.shape[1]) if red(row[x]))     # right of the red palette swatch
    col = img[:, x0 + 40]
    y0 = next(y for y in range(HEADER_BOTTOM, img.shape[0]) if red(col[y]))
    t.page_rect = (x0 + 1, y0 + 1, x0 + PAGE_W, y0 + PAGE_H)
    t.note(f"page at {t.page_rect[:2]}, link at {t.pt(*INTERNAL)}")


def canvas(img: Frame) -> Frame:
    return img[CANVAS[0], CANVAS[1]]


def ctrl_click(t: T, x: int, y: int) -> None:
    t.move(x, y)
    time.sleep(0.05)
    t.mod_down("ctrl")
    time.sleep(0.03)
    t.click(x, y)
    t.mod_up("ctrl")


@scenario("pdflinks.hand_click_follows_and_back", "pdf")
def hand_click_follows_and_back(t: T) -> None:
    """With the Hand tool a click on an internal link jumps there; Alt+Left (or the toast's Back) returns."""
    home = start(t)
    t.key("g")                                   # Hand
    t.park_pointer()
    home = t.settle(timeout=2, quiet=0.3)
    t.move(*t.pt(*INTERNAL))
    time.sleep(0.2)
    t.move(*t.pt(INTERNAL[0] + 3, INTERNAL[1]))  # a second motion event updates the tooltip
    time.sleep(1.5)                              # tooltip delay
    hover = t.settle(timeout=2, quiet=0.3)
    t.snap("hover", hover)
    x, y = t.pt(*INTERNAL)
    near = (slice(y + 20, y + 90), slice(max(0, x - 150), x + 250))  # below the pointer: tooltip, not cursor
    t.check(frame_diff(home[near], hover[near]) > 300, "hovering a link shows where it goes",
            str(frame_diff(home[near], hover[near])))
    # the hovered link is highlighted: its area (here the title, white around black text) gets tinted
    t.move(*t.pt(URI_SPOT[0], URI_SPOT[1]))
    time.sleep(0.1)
    t.move(*t.pt(URI_SPOT[0] + 3, URI_SPOT[1]))
    uri_hover = t.settle(timeout=2, quiet=0.3)
    t.snap("hover-uri", uri_hover)
    lx0, ly0 = t.pt(330, 55)                     # inside the title link, right of the text (white page)
    tint = uri_hover[ly0:ly0 + 20, lx0:lx0 + 40].reshape(-1, 3).mean(axis=0)
    t.check(tint.min() < 245, "the hovered link's area is highlighted", str(tint))
    t.click(*t.pt(*INTERNAL))
    t.park_pointer()
    jumped = t.settle(timeout=3, quiet=0.4)
    t.snap("jumped", jumped)
    t.check(frame_diff(canvas(home), canvas(jumped)) > 2000, "a click on the link shows the linked page",
            str(frame_diff(canvas(home), canvas(jumped))))
    t.check(frame_diff(home[640:700], jumped[640:700]) > 500, "a toast offers to go back",
            str(frame_diff(home[640:700], jumped[640:700])))
    t.key("Left", ["alt"])
    back = t.settle(timeout=3, quiet=0.4)
    t.snap("back", back)
    t.check(frame_diff(canvas(home), canvas(back)) < 300, "Alt+Left returns to where the link was clicked",
            str(frame_diff(canvas(home), canvas(back))))


@scenario("pdflinks.hand_drag_does_not_follow", "pdf")
def hand_drag_does_not_follow(t: T) -> None:
    """Panning with the Hand tool that starts on a link scrolls; it does not follow the link."""
    start(t)
    t.key("g")
    x, y = t.pt(*INTERNAL)
    t.drag([(x, y), (x, y - 60)], step=4)
    t.park_pointer()
    after = t.settle(timeout=3, quiet=0.4)
    t.snap("after-pan", after)
    t.key("Left", ["alt"])                       # nothing to go back to if no link was followed
    back = t.settle(timeout=2, quiet=0.4)
    t.check(frame_diff(canvas(after), canvas(back)) < 300, "dragging over a link does not follow it",
            str(frame_diff(canvas(after), canvas(back))))


@scenario("pdflinks.pen_needs_ctrl", "pdf")
def pen_needs_ctrl(t: T) -> None:
    """With the pen a click on a link draws as usual; Ctrl+click follows it without drawing."""
    home = start(t)
    t.key("p")
    t.click(*t.pt(*INTERNAL))
    t.park_pointer()
    dot = t.settle(timeout=2, quiet=0.3)
    t.check(frame_diff(canvas(home), canvas(dot)) < 400, "a plain pen click stays on the page",
            str(frame_diff(canvas(home), canvas(dot))))
    ctrl_click(t, *t.pt(INTERNAL[0] + 20, INTERNAL[1]))
    t.park_pointer()
    jumped = t.settle(timeout=3, quiet=0.4)
    t.snap("ctrl-click", jumped)
    t.check(frame_diff(canvas(home), canvas(jumped)) > 2000, "Ctrl+click with the pen follows the link",
            str(frame_diff(canvas(home), canvas(jumped))))
    t.check(t.save(via="shortcut"), "save")
    t.check(len(t.doc().strokes) == 1, "only the plain click drew; the Ctrl+click did not",
            str(len(t.doc().strokes)))


@scenario("pdflinks.smart_select_click_follows", "pdf")
def smart_select_click_follows(t: T) -> None:
    """With Smart Select a click on a link (no object there) follows it."""
    home = start(t)
    t.key("v")
    t.park_pointer()
    home = t.settle(timeout=2, quiet=0.3)
    t.click(*t.pt(*INTERNAL))
    t.park_pointer()
    jumped = t.settle(timeout=3, quiet=0.4)
    t.check(frame_diff(canvas(home), canvas(jumped)) > 2000, "Smart Select click follows the link",
            str(frame_diff(canvas(home), canvas(jumped))))


def click_uri_link(t: T) -> tuple[Frame, bool]:
    """Click the URI link; returns the frame from before the click and whether the confirmation dialog showed up."""
    t.key("g")
    t.park_pointer()
    before = t.settle(timeout=2, quiet=0.3)
    t.click(*t.pt(*URI_SPOT))
    shown = t.wait_for(lambda: frame_diff(before, t.frame()) > 8000, 6, 0.15)
    return before, bool(shown)


@scenario("pdflinks.uri_opens_in_default_app", "pdf")
def uri_opens_in_default_app(t: T) -> None:
    """A link with an unknown scheme asks first; confirming ("Open") hands the URI to the desktop's handler."""
    out = register_uri_handler(t)
    start(t)
    before, shown = click_uri_link(t)
    t.snap("confirm")
    t.check(shown, "a click on a non-web link asks for confirmation")
    time.sleep(1.0)
    t.check(not out.exists(), "the handler has not run before the user confirms",
            repr(out.read_text() if out.exists() else None))
    t.key("Tab")                                 # focus: Cancel (default) -> Open
    t.key("Return")
    ok = t.wait_for(lambda: out.exists() and out.read_text() == URI, 8)
    t.check(bool(ok), "confirming opens the link's URI with the default handler",
            repr(out.read_text() if out.exists() else None))
    after = t.settle(timeout=3, quiet=0.3)
    t.check(frame_diff(before, after) < 4000, "the confirmation is gone afterwards",
            str(frame_diff(before, after)))


@scenario("pdflinks.uri_cancel_does_not_open", "pdf")
def uri_cancel_does_not_open(t: T) -> None:
    """Escape (and the Cancel button) dismiss the confirmation without launching anything."""
    out = register_uri_handler(t)
    start(t)
    before, shown = click_uri_link(t)
    t.check(shown, "a click on a non-web link asks for confirmation")
    t.key("Escape")
    after = t.settle(timeout=3, quiet=0.3)
    t.snap("escaped")
    t.check(frame_diff(before, after) < 4000, "Escape closes the confirmation", str(frame_diff(before, after)))
    time.sleep(1.5)
    t.check(not out.exists(), "Escape does not open the link", repr(out.read_text() if out.exists() else None))
    # Enter on the default (Cancel) response must not open it either
    _, shown = click_uri_link(t)
    t.check(shown, "the confirmation can be asked again")
    t.key("Return")
    after = t.settle(timeout=3, quiet=0.3)
    t.check(frame_diff(before, after) < 4000, "Enter picks the safe default and closes the dialog",
            str(frame_diff(before, after)))
    time.sleep(1.5)
    t.check(not out.exists(), "Enter (default Cancel) does not open the link",
            repr(out.read_text() if out.exists() else None))

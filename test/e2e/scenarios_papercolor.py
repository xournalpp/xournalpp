"""A coloured page must never flash white before its render job finishes (document open, far scroll).

The page placeholder painted while the first render is pending used to be plain white. Frames are grabbed as fast as
grim allows while the window maps / the view jumps, and every frame is scanned for a white page-sized area.
"""
import random
import time
from collections.abc import Callable, Sequence

from e2elib import (Frame, StrokeSpec, T, count_color, scenario)

DARK_BLUE = "#1a237eff"
DARK_BLUE_RGB = (0x1A, 0x23, 0x7E)
# canvas area that never holds chrome at 1280x720 (below header bar + toolbar, above the bottom bar)
BOX = (180, 190, 1100, 640)
PAGE_W, PAGE_H = 800, 480


def white_px(img: Frame) -> int:
    """Pixels in BOX that are white (>= 250 on all channels): a white page placeholder is ~ 800x480 of them."""
    x0, y0, x1, y1 = BOX
    c = img[y0:y1, x0:x1]
    return int(((c[..., 0] >= 250) & (c[..., 1] >= 250) & (c[..., 2] >= 250)).sum())


def blue_px(img: Frame) -> int:
    x0, y0, x1, y1 = BOX
    return count_color(img[y0:y1, x0:x1], DARK_BLUE_RGB, tol=70)


# canvas strip left of the (centred, 800 px wide) page: only canvas background belongs there
MARGIN = (180, 190, 220, 640)


def margin_blue_px(img: Frame) -> int:
    """Page colour outside the page: the placeholder flooding the whole canvas instead of just the page."""
    x0, y0, x1, y1 = MARGIN
    return count_color(img[y0:y1, x0:x1], DARK_BLUE_RGB, tol=70)


def yellow_px(img: Frame) -> int:
    x0, y0, x1, y1 = BOX
    return count_color(img[y0:y1, x0:x1], (0xFF, 0xD5, 0x4F), tol=40)


def placeholder_frames(frames: Sequence[Frame]) -> list[Frame]:
    """Frames where the blue page is up but its strokes are not (the placeholder phase). Informational: it shows
    that the capture really caught the interval the test is about."""
    return [f for f in frames if blue_px(f) > 100_000 and yellow_px(f) < 150]


def busy_strokes(pages: int, per_page: int, seed: int = 7) -> list[StrokeSpec]:
    """Many small strokes per page so that the render job takes long enough for the placeholder to be seen."""
    rnd = random.Random(seed)
    out: list[StrokeSpec] = []
    for p in range(pages):
        for _ in range(per_page):
            x, y = rnd.uniform(20, PAGE_W - 40), rnd.uniform(20, PAGE_H - 40)
            pts = [(x + 12 * i, y + rnd.uniform(-6, 6)) for i in range(8)]
            out.append({"page": p, "color": "#ffd54fff", "width": 1.4, "pts": pts})
    return out


def scan(t: T, seconds: float, label: str, stop_when: Callable[[Frame], bool] | None = None) -> list[Frame]:
    """Grab frames back to back. Returns (frames, worst white count, first frame index with the blue page)."""
    frames: list[Frame] = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < seconds:
        img = t.frame()
        frames.append(img)
        if stop_when and stop_when(img):
            break
    return frames


@scenario("papercolor.no_white_flash_on_open", "render")
def no_white_flash_on_open(t: T) -> None:
    t.page_w = PAGE_W
    doc = t.fixture("blue.xopp", pages=3, width=PAGE_W, height=PAGE_H, bg=f"solid:{DARK_BLUE}:lined",
                    strokes=busy_strokes(3, 1500))
    t.sess.fresh_frame()
    t.launch(doc, wait=False)
    frames: list[Frame] = []
    t_end = time.monotonic() + 25
    seen_page = 0
    while time.monotonic() < t_end:
        img = t.frame()
        frames.append(img)
        if blue_px(img) > 100_000:
            seen_page += 1
            if seen_page >= 3:
                break
    worst = max(range(len(frames)), key=lambda i: white_px(frames[i]))
    t.snap("worst_white", frames[worst])
    t.snap("last", frames[-1])
    ph = placeholder_frames(frames)
    t.note(f"{len(frames)} frames, {len(ph)} caught the coloured placeholder phase")
    if ph:
        t.snap("placeholder", ph[0])
    t.check(blue_px(frames[-1]) > 100_000, "the dark blue page ends up on screen",
            f"{len(frames)} frames, blue px {blue_px(frames[-1])}")
    t.check(white_px(frames[worst]) < 20_000, "no frame shows a white page area while the document opens",
            f"{len(frames)} frames, worst frame {worst} has {white_px(frames[worst])} white px")
    flood = max(range(len(frames)), key=lambda i: margin_blue_px(frames[i]))
    t.snap("worst_margin", frames[flood])
    t.check(margin_blue_px(frames[flood]) < 200, "the page colour never spills outside the page while it loads",
            f"worst frame {flood} has {margin_blue_px(frames[flood])} page-coloured px left of the page")


@scenario("papercolor.no_white_flash_on_far_scroll", "render")
def no_white_flash_on_far_scroll(t: T) -> None:
    t.page_w = PAGE_W
    pages = 60
    doc = t.fixture("blue_long.xopp", pages=pages, width=PAGE_W, height=PAGE_H, bg=f"solid:{DARK_BLUE}:lined",
                    strokes=busy_strokes(pages, 600))
    t.launch(doc)
    t.park_pointer()
    t.move(640, 420)
    t.settle(timeout=8)
    t.check(blue_px(t.frame()) > 100_000, "first page shows in dark blue before scrolling")
    worst_white, n, worst_margin = 0, 0, 0
    worst_img: Frame | None = None
    ph: list[Frame] = []
    for _ in range(4):
        t.scroll(dy=400)           # far jump (many wheel steps): lands on pages that were never rendered
        for _ in range(12):
            img = t.frame()
            n += 1
            if blue_px(img) > 100_000 and yellow_px(img) < 150:
                ph.append(img)
            worst_margin = max(worst_margin, margin_blue_px(img))
            w = white_px(img)
            if w > worst_white:
                worst_white, worst_img = w, img
    t.snap("after_scroll", t.frame())
    t.note(f"{n} frames, {len(ph)} caught the coloured placeholder phase")
    if ph:
        t.snap("placeholder", ph[0])
    if worst_img is not None:
        t.snap("worst_white", worst_img)
    t.check(worst_white < 20_000, "scrolling to far, never-rendered pages never shows a white page area",
            f"{n} frames, worst has {worst_white} white px")
    t.check(worst_margin < 200, "the page colour never spills outside the pages while they load",
            f"worst frame has {worst_margin} page-coloured px left of the page")

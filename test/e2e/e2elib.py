"""
Xournal++ interactive end-to-end harness (stdlib + numpy).

Everything the application sees arrives through the *real* input path:

    xopp-inject (zwlr_virtual_pointer_v1 / zwp_virtual_keyboard_v1)
      -> wlroots compositor (cage, headless backend)
      -> wl_pointer / wl_keyboard events on the app's surface
      -> GDK Wayland backend -> GdkEvent -> GtkEventController / GtkGesture
      -> Xournal++ InputContext / handlers

Assertions are made on (i) the saved .xopp file, (ii) pixels grabbed with grim from the compositor.

The application has a single keyboard-first chrome: a header bar with the tool strip, a floating colour palette on the
canvas and a status line. Scenarios drive it with bare keys, accelerators and the Ctrl+K command palette wherever
possible (``T.tool``, ``T.command``, ``T.combo``); the calibrated pointer targets below (``KEYBOARD``, ``SWATCH``,
``STATUS``, ``DROPDOWN``) are for the tests whose point is the pointer itself.

The whole package is checked with strict pyright (``test/e2e/pyrightconfig.json``).
"""
from __future__ import annotations

import base64
import gzip
import os
import re
import shutil
import struct
import subprocess
import tempfile
import threading
import time
import traceback
import xml.etree.ElementTree as ET
import zlib
from collections.abc import Callable, Mapping, Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import IO, Literal, TypeAlias, Required, TypedDict, cast

import numpy as np
import numpy.typing as npt

SCREEN_W, SCREEN_H = 1280, 720
APP_ID = "com.github.xournalpp.xournalpp"

Point: TypeAlias = tuple[int, int]
Rect: TypeAlias = tuple[int, int, int, int]  # x0, y0, x1, y1
Frame: TypeAlias = npt.NDArray[np.uint8]  # H x W x 3 RGB screenshot
Pt: TypeAlias = tuple[float, float]
RGB: TypeAlias = Sequence[int]


# ----------------------------------------------------------------------------------------------------------------
# UI geometry at 1280x720 (cage headless output). The layout is deterministic in this environment; the numbers are
# calibrated from screenshots. Only pointer-driven tests use them.
# ----------------------------------------------------------------------------------------------------------------
HEADER_BOTTOM = 54            # the header bar (tool strip) ends here, the canvas starts
STATUS_TOP = 692              # the status line starts here, the canvas ends
CANVAS_X0 = 56                # right of the floating colour palette (x 10..50)
CANVAS_Y0, CANVAS_Y1 = HEADER_BOTTOM + 2, STATUS_TOP - 2
PARK: Point = (1245, 380)     # harmless pointer spot: canvas margin, clear of palette, strip, sidebar and page

STRIP_Y = 27                  # centre line of the header bar buttons
PILL_RGB = (207, 224, 246)    # tint of a checked tool strip button
PALETTE_ENTRY_RGB = (235, 235, 235)   # background of the command palette's search entry


@dataclass(frozen=True)
class Layout:
    """A toolbar layout: its name in the layout list and the centres of the header bar tool strip buttons."""

    name: str
    strip: Mapping[str, Point]


# Header bar items that every layout shares.
_HEADER_COMMON: dict[str, Point] = {
    "undo": (23, STRIP_Y), "redo": (63, STRIP_Y),
    "search": (1177, STRIP_Y), "sidebar": (1217, STRIP_Y), "menu": (1257, STRIP_Y),
}

# "Keyboard" (default): select, pen, highlighter, eraser, laser, text, LaTeX, image, shapes, fill, five sizes.
KEYBOARD = Layout("Keyboard", {
    **_HEADER_COMMON,
    "select": (310, STRIP_Y), "pen": (353, STRIP_Y), "pen_dd": (383, STRIP_Y),
    "highlighter": (418, STRIP_Y), "eraser": (455, STRIP_Y), "eraser_dd": (485, STRIP_Y),
    "laser": (519, STRIP_Y), "laser_dd": (551, STRIP_Y), "text": (587, STRIP_Y), "latex": (623, STRIP_Y),
    "image": (659, STRIP_Y), "shape": (702, STRIP_Y), "shape_dd": (732, STRIP_Y), "fill": (768, STRIP_Y),
    "size_very_fine": (811, STRIP_Y), "size_fine": (841, STRIP_Y), "size_medium": (871, STRIP_Y),
    "size_thick": (901, STRIP_Y), "size_very_thick": (931, STRIP_Y),
})

# "Keyboard (more tools)": adds region select, vertical space, hand, link and the shape recognizer.
KEYBOARD_MORE = Layout("Keyboard (more tools)", {
    **_HEADER_COMMON,
    "select": (205, STRIP_Y), "select_region": (241, STRIP_Y), "select_dd": (271, STRIP_Y),
    "vspace": (307, STRIP_Y), "hand": (343, STRIP_Y), "pen": (385, STRIP_Y), "pen_dd": (416, STRIP_Y),
    "highlighter": (451, STRIP_Y), "eraser": (488, STRIP_Y), "eraser_dd": (518, STRIP_Y),
    "laser": (550, STRIP_Y), "laser_dd": (584, STRIP_Y), "text": (620, STRIP_Y), "link": (656, STRIP_Y),
    "latex": (692, STRIP_Y), "image": (728, STRIP_Y), "shape": (771, STRIP_Y), "shape_dd": (801, STRIP_Y),
    "recognizer": (837, STRIP_Y), "fill": (873, STRIP_Y),
    "size_very_fine": (916, STRIP_Y), "size_fine": (946, STRIP_Y), "size_medium": (976, STRIP_Y),
    "size_thick": (1006, STRIP_Y), "size_very_thick": (1036, STRIP_Y),
})

# The floating colour palette: ten swatches in palette order (keys 1..9, 0), then the custom colour button.
COLORS = ("black", "green", "cyan", "lime", "blue", "gray", "red", "magenta", "orange", "yellow")
SWATCH_X = 30
SWATCH_Y0, SWATCH_DY = 166, 40


def swatch_point(name: str) -> Point:
    return SWATCH_X, SWATCH_Y0 + SWATCH_DY * COLORS.index(name)


# Clickable parts of the status line.
STATUS: Mapping[str, Point] = {"page": (1115, 706), "layer": (1191, 706), "zoom": (1253, 706)}

# Popover entries of the tool strip's dropdown arrows (the "Keyboard" layout): (x, y) of each row.
DROPDOWN: Mapping[str, Mapping[str, Point]] = {
    "shape": {"rect": (700, 83), "ellipse": (700, 113), "arrow": (700, 143), "double_arrow": (700, 173),
              "line": (700, 203), "coords": (700, 233), "spline": (700, 263), "recognizer": (700, 293)},
    "eraser": {"standard": (485, 76), "whiteout": (485, 104), "delete": (485, 132)},
}

# Tool -> bare key (the same keys the shortcut sheet lists).
TOOL_KEYS: Mapping[str, str] = {"pen": "p", "highlighter": "h", "eraser": "e", "text": "t", "image": "i",
                                "latex": "m", "laser": "l", "select": "v", "hand": "g"}
# Selection tools have no dropdown in the "Keyboard" layout: pick them with their accelerator or, without one, with a
# query that matches only their Ctrl+K command ("select rectangle" would also rank "Select Text In Rectangle").
SELECT_ACCELS: Mapping[str, str] = {"rect": "ctrl+shift+r", "region": "ctrl+shift+g", "object": "ctrl+shift+o"}
SELECT_COMMANDS: Mapping[str, str] = {"smart": "smart select", "ml_rect": "multi rectangle",
                                      "ml_region": "multi region"}
# Tools without a bare key: their menu accelerator, or the Ctrl+K command that selects them.
TOOL_ACCELS: Mapping[str, str] = {"link": "ctrl+shift+u", "pdf_text": "ctrl+shift+w", "pdf_text_rect": "ctrl+shift+y",
                                  "vspace": "ctrl+shift+v"}
TOOL_COMMANDS: Mapping[str, str] = {"setsquare": "setsquare", "compass": "compass"}


# ----------------------------------------------------------------------------------------------------------------
# image helpers
# ----------------------------------------------------------------------------------------------------------------
def parse_ppm(data: bytes) -> Frame:
    # "P6\n<w> <h>\n255\n<raw>"
    parts = data.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    return np.ndarray(shape=(h, w, 3), dtype=np.uint8, buffer=parts[3])


def write_png(path: str | Path, img: Frame) -> None:
    h, w = img.shape[:2]
    raw = b"".join(b"\x00" + img[y].tobytes() for y in range(h))

    def chunk(tag: bytes, body: bytes) -> bytes:
        c = struct.pack(">I", len(body)) + tag + body
        return c + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    Path(path).write_bytes(png)


def write_solid_png(path: str | Path, w: int, h: int, rgb: RGB = (255, 0, 0), pattern: bool = True) -> None:
    img: Frame = np.zeros((h, w, 3), dtype=np.uint8)
    img[:, :] = tuple(rgb)
    if pattern:
        img[: h // 2, : w // 2] = (0, 0, 255)
        img[h // 2 :, w // 2 :] = (0, 160, 0)
    write_png(path, img)


def region(img: Frame, x0: float, y0: float, x1: float, y1: float) -> Frame:
    return img[max(0, int(y0)) : int(y1), max(0, int(x0)) : int(x1)]


def count_color(img: Frame, rgb: RGB, tol: int = 40) -> int:
    d = np.abs(img.astype(int) - np.array(rgb, dtype=int)).sum(axis=2)
    return int((d <= tol).sum())


def frame_diff(a: Frame, b: Frame, thresh: int = 24) -> int:
    d = np.abs(a.astype(int) - b.astype(int)).sum(axis=2)
    return int((d > thresh).sum())


def bbox_of_mask(mask: npt.NDArray[np.bool_]) -> Rect | None:
    ys, xs = mask.nonzero()
    if len(xs) == 0:
        return None
    return int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())


# ----------------------------------------------------------------------------------------------------------------
# .xopp helpers
# ----------------------------------------------------------------------------------------------------------------
@dataclass
class Stroke:
    tool: str
    color: str
    width: float
    pts: list[Pt]
    attrs: dict[str, str]
    layer: int = 0
    page: int = 0

    @property
    def bbox(self) -> tuple[float, float, float, float]:
        xs = [p[0] for p in self.pts]
        ys = [p[1] for p in self.pts]
        return min(xs), min(ys), max(xs), max(ys)


@dataclass
class TextItem:
    font: str
    size: float
    color: str
    x: float
    y: float
    text: str
    attrs: dict[str, str]
    page: int = 0
    layer: int = 0


@dataclass
class ImageItem:
    left: float
    top: float
    right: float
    bottom: float
    attrs: dict[str, str]
    page: int = 0
    layer: int = 0

    @property
    def w(self) -> float:
        return self.right - self.left

    @property
    def h(self) -> float:
        return self.bottom - self.top


class LayerData(TypedDict):
    strokes: list[Stroke]
    texts: list[TextItem]
    images: list[ImageItem]
    name: str | None


class PageData(TypedDict):
    width: float
    height: float
    bg: dict[str, str]
    layers: list[LayerData]


@dataclass
class Doc:
    pages: list[PageData] = field(default_factory=lambda: list[PageData]())
    path: str = ""

    @property
    def strokes(self) -> list[Stroke]:
        return [s for p in self.pages for layer in p["layers"] for s in layer["strokes"]]

    @property
    def texts(self) -> list[TextItem]:
        return [s for p in self.pages for layer in p["layers"] for s in layer["texts"]]

    @property
    def images(self) -> list[ImageItem]:
        return [s for p in self.pages for layer in p["layers"] for s in layer["images"]]


def read_xopp(path: str | Path) -> Doc:
    raw = Path(path).read_bytes()
    try:
        raw = gzip.decompress(raw)
    except OSError:
        pass
    root = ET.fromstring(raw)
    doc = Doc(path=str(path))
    for pi, pnode in enumerate(root.findall("page")):
        bg = pnode.find("background")
        page: PageData = {
            "width": float(pnode.get("width") or 0),
            "height": float(pnode.get("height") or 0),
            "bg": dict(bg.attrib) if bg is not None else {},
            "layers": [],
        }
        for li, lnode in enumerate(pnode.findall("layer")):
            layer: LayerData = {"strokes": [], "texts": [], "images": [], "name": lnode.get("name")}
            for s in lnode.findall("stroke"):
                widths = (s.get("width") or "0").split()
                nums = [float(v) for v in (s.text or "").split()]
                pts = [(nums[i], nums[i + 1]) for i in range(0, len(nums) - 1, 2)]
                layer["strokes"].append(Stroke(s.get("tool", "pen"), s.get("color", ""), float(widths[0]), pts,
                                               dict(s.attrib), li, pi))
            for t in lnode.findall("text"):
                layer["texts"].append(TextItem(t.get("font", ""), float(t.get("size", 0)), t.get("color", ""),
                                               float(t.get("x", 0)), float(t.get("y", 0)), t.text or "",
                                               dict(t.attrib), pi, li))
            for i in lnode.findall("image"):
                layer["images"].append(ImageItem(float(i.get("left", 0)), float(i.get("top", 0)),
                                                 float(i.get("right", 0)), float(i.get("bottom", 0)),
                                                 dict(i.attrib), pi, li))
            page["layers"].append(layer)
        doc.pages.append(page)
    return doc


class StrokeSpec(TypedDict, total=False):
    """A stroke of a generated fixture document."""

    page: int
    layer: int
    tool: str
    color: str
    width: float
    pts: Sequence[Pt]


class ImageSpec(TypedDict, total=False):
    """An image of a generated fixture document (``file`` is read and embedded)."""

    page: int
    layer: int
    file: Required[str | Path]
    x: Required[float]
    y: Required[float]
    w: Required[float]
    h: Required[float]


def write_xopp(path: str | Path, pages: int = 1, width: float = 595.275590551181, height: float = 841.889763779528,
               bg: str = "solid:#ffffffff:plain", strokes: Sequence[StrokeSpec] = (),
               pdf: str | Path | None = None, layers: int = 1, images: Sequence[ImageSpec] = ()) -> None:
    """Create a minimal fixture document."""
    ns = ["<?xml version='1.0' standalone='no'?>", '<xournal creator="xopp-e2e" fileversion="4">', "<title>fixture</title>"]
    for p in range(pages):
        ns.append(f'<page width="{width}" height="{height}">')
        if pdf and p == 0:
            ns.append(f'<background type="pdf" domain="absolute" filename="{pdf}" pageno="1"/>')
        elif pdf:
            ns.append(f'<background type="pdf" pageno="{p + 1}"/>')
        else:
            _, color, style = bg.split(":")
            ns.append(f'<background type="solid" color="{color}" style="{style}"/>')
        for layer in range(layers):
            ns.append("<layer>")
            for s in strokes:
                if s.get("page", 0) == p and s.get("layer", 0) == layer:
                    pts = " ".join(f"{x:.2f} {y:.2f}" for x, y in s.get("pts", ()))
                    ns.append(
                        f'<stroke tool="{s.get("tool", "pen")}" color="{s.get("color", "#000000ff")}" '
                        f'width="{s.get("width", 1.41)}">{pts}</stroke>'
                    )
            for im in images:
                if im.get("page", 0) == p and im.get("layer", 0) == layer:
                    data = base64.b64encode(Path(im["file"]).read_bytes()).decode()
                    ns.append(f'<image left="{im["x"]}" top="{im["y"]}" right="{im["x"] + im["w"]}" '
                              f'bottom="{im["y"] + im["h"]}">{data}</image>')
            ns.append("</layer>")
        ns.append("</page>")
    ns.append("</xournal>")
    with gzip.open(path, "wb") as f:
        f.write("\n".join(ns).encode())


def make_pdf(path: str | Path, pages: int = 2, texts: Sequence[str] | None = None,
             links: Sequence[tuple[int, tuple[int, int, int, int], int | str]] = ()) -> None:
    """Hand-written minimal PDF (Helvetica text, 612x792) - no external dependencies.

    links: (page index, (x1, y1, x2, y2) in PDF points from the bottom left, target) where target is a page index
    (internal link) or a URI string.
    """
    texts = texts or [f"E2E PDF page {i + 1}" for i in range(pages)]
    objs: list[bytes] = []
    objs.append(b"<< /Type /Catalog /Pages 2 0 R >>")
    kids = " ".join(f"{3 + 2 * i} 0 R" for i in range(pages))
    objs.append(f"<< /Type /Pages /Kids [{kids}] /Count {pages} >>".encode())
    fontobj = 3 + 2 * pages
    annot_nums: dict[int, list[int]] = {}
    for n, (pg, _rect, _target) in enumerate(links):
        annot_nums.setdefault(pg, []).append(fontobj + 1 + n)
    for i in range(pages):
        annots = ""
        if i in annot_nums:
            annots = " /Annots [" + " ".join(f"{a} 0 R" for a in annot_nums[i]) + "]"
        objs.append(
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents {4 + 2 * i} 0 R "
            f"/Resources << /Font << /F1 {fontobj} 0 R >> >>{annots} >>".encode()
        )
        stream = f"BT /F1 40 Tf 72 700 Td ({texts[i]}) Tj ET 0.9 0.2 0.2 rg 72 500 200 120 re f".encode()
        objs.append(b"<< /Length %d >>\nstream\n" % len(stream) + stream + b"\nendstream")
    objs.append(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>")
    for _pg, (x1, y1, x2, y2), target in links:
        if isinstance(target, int):
            action = f"/Dest [{3 + 2 * target} 0 R /XYZ null null null]"
        else:
            action = f"/A << /S /URI /URI ({target}) >>"
        objs.append(f"<< /Type /Annot /Subtype /Link /Rect [{x1} {y1} {x2} {y2}] /Border [0 0 0] {action} >>"
                    .encode())
    out = bytearray(b"%PDF-1.4\n")
    offs: list[int] = []
    for i, o in enumerate(objs):
        offs.append(len(out))
        out += f"{i + 1} 0 obj\n".encode() + o + b"\nendobj\n"
    xref = len(out)
    out += f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode()
    for o in offs:
        out += f"{o:010d} 00000 n \n".encode()
    out += f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    Path(path).write_bytes(bytes(out))


def make_gif(path: str | Path, frames: int = 4, size: int = 96) -> bool:
    """Animated GIF through ffmpeg (changes colour every frame)."""
    try:
        subprocess.run(
            ["ffmpeg", "-y", "-loglevel", "error", "-f", "lavfi", "-i",
             f"testsrc2=size={size}x{size}:rate=4:duration={frames / 4}", "-loop", "0", str(path)],
            check=True, timeout=30)
        return True
    except Exception:
        return False


# ----------------------------------------------------------------------------------------------------------------
# keyboard helpers
# ----------------------------------------------------------------------------------------------------------------
MOD_KEYS = {"ctrl": "Control_L", "control": "Control_L", "shift": "Shift_L", "alt": "Alt_L", "super": "Super_L"}


class Injector:
    """Wrapper around the xopp-inject helper (one process per compositor)."""

    def __init__(self, binary: str, env: Mapping[str, str], w: int = SCREEN_W, h: int = SCREEN_H) -> None:
        self.proc = subprocess.Popen(
            [binary, "-W", str(w), "-H", str(h)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, env=dict(env), text=True, bufsize=1)
        assert self.proc.stdin is not None and self.proc.stdout is not None and self.proc.stderr is not None
        self.stdin: IO[str] = self.proc.stdin
        self.stdout: IO[str] = self.proc.stdout
        line = self.stdout.readline().strip()
        if line != "ready":
            err = self.proc.stderr.read() if self.proc.poll() is not None else ""
            raise RuntimeError(f"xopp-inject did not become ready: {line!r} {err}")
        self.lock = threading.Lock()

    def cmd(self, line: str) -> None:
        with self.lock:
            self.stdin.write(line + "\n")
            self.stdin.flush()
            r = self.stdout.readline().strip()
        if r != "ok":
            raise RuntimeError(f"inject '{line}' -> {r!r}")

    def close(self) -> None:
        try:
            self.cmd("quit")
        except Exception:
            pass
        try:
            self.proc.wait(timeout=2)
        except Exception:
            self.proc.kill()


# ----------------------------------------------------------------------------------------------------------------
# Session: private D-Bus + cage + capture
# ----------------------------------------------------------------------------------------------------------------
class Session:
    def __init__(self, build_dir: Path, art_dir: Path, video: bool = True, fps: int = 20,
                 renderer: str | None = None, inject: str | None = None, log_dir: Path | None = None) -> None:
        self.inject_bin = inject
        self.build_dir = Path(build_dir).resolve()
        self.art = Path(art_dir).resolve()
        # per-session files (cage.log, raw video); several sessions can share one artifact dir by using distinct log dirs
        self.log_dir = Path(log_dir).resolve() if log_dir else self.art
        self.video = video
        self.fps = fps
        self.renderer = renderer
        self.rt = Path(tempfile.mkdtemp(prefix="xopp-e2e-rt-"))
        os.chmod(self.rt, 0o700)
        self.base_env: dict[str, str] = {k: v for k, v in os.environ.items() if k not in
                                         ("WAYLAND_DISPLAY", "DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "XDG_SESSION_TYPE")}
        self.base_env.update(XDG_RUNTIME_DIR=str(self.rt), GDK_BACKEND="wayland", NO_AT_BRIDGE="1",
                             LC_ALL="C.UTF-8", LANG="C.UTF-8", LANGUAGE="C",
                             GSETTINGS_BACKEND="memory", GTK_USE_PORTAL="0", GIO_USE_VFS="local",
                             GIO_USE_VOLUME_MONITOR="unix")
        self.procs: list[subprocess.Popen[str] | subprocess.Popen[bytes]] = []
        self.frame: Frame | None = None
        self.frame_seq = 0
        self.frame_t0 = 0.0
        self.frame_lock = threading.Condition()
        self.stop_capture = threading.Event()
        self.ffmpeg: subprocess.Popen[bytes] | None = None
        self.cap_thread: threading.Thread | None = None
        self.cage_log: IO[bytes] | None = None
        self.inj: Injector | None = None
        self.t_start = time.monotonic()
        self.markers: list[tuple[float, str]] = []

    # -- lifecycle ----------------------------------------------------------------------------------------------
    def start(self) -> None:
        self.art.mkdir(parents=True, exist_ok=True)
        self.log_dir.mkdir(parents=True, exist_ok=True)
        # private session bus: no <servicedir>, so nothing (portals, keyrings, file managers...) is auto-activated
        conf = self.rt / "bus.conf"
        conf.write_text(
            "<!DOCTYPE busconfig PUBLIC '-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN' "
            "'http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd'>\n"
            f"<busconfig><type>session</type><listen>unix:path={self.rt}/bus</listen><auth>EXTERNAL</auth>"
            "<policy context='default'><allow send_destination='*' eavesdrop='true'/><allow eavesdrop='true'/>"
            "<allow own='*'/></policy></busconfig>\n")
        bus = subprocess.Popen(["dbus-daemon", f"--config-file={conf}", "--nofork", "--print-address=1"],
                               env=self.base_env, stdout=subprocess.PIPE, text=True)
        self.procs.append(bus)
        assert bus.stdout is not None
        addr = bus.stdout.readline().strip()
        if not addr:
            raise RuntimeError("dbus-daemon failed to start")
        self.base_env["DBUS_SESSION_BUS_ADDRESS"] = addr
        # compositor
        cenv = dict(self.base_env, WLR_BACKENDS="headless", WLR_LIBINPUT_NO_DEVICES="1")
        if os.environ.get("XOPP_E2E_WLR_RENDERER"):
            cenv["WLR_RENDERER"] = os.environ["XOPP_E2E_WLR_RENDERER"]
        self.cage_log = open(self.log_dir / "cage.log", "wb")
        cage = subprocess.Popen(["cage", "-d", "--", "sleep", "86400"], env=cenv, stdout=self.cage_log,
                                stderr=subprocess.STDOUT)
        self.procs.append(cage)
        sock = self.rt / "wayland-0"
        t0 = time.monotonic()
        while not sock.exists():
            if cage.poll() is not None or time.monotonic() - t0 > 15:
                raise RuntimeError("cage did not start; see " + str(self.log_dir / "cage.log"))
            time.sleep(0.05)
        self.base_env["WAYLAND_DISPLAY"] = "wayland-0"
        time.sleep(0.3)
        self.inj = Injector(self.inject_bin or str(self.build_dir / "e2e" / "xopp-inject"), self.base_env)
        self._start_capture()
        self.fresh_frame()  # prime

    def inject(self, line: str) -> None:
        """Send one command to the input injector (after start())."""
        assert self.inj is not None, "Session.start() was not called"
        self.inj.cmd(line)

    def _start_capture(self) -> None:
        if self.video:
            vpath = self.log_dir / "e2e-raw.mp4"
            self.ffmpeg = subprocess.Popen(
                ["ffmpeg", "-y", "-loglevel", "error", "-use_wallclock_as_timestamps", "1", "-f", "image2pipe",
                 "-c:v", "ppm", "-i", "-", "-vf", f"fps={self.fps},format=yuv420p", "-c:v", "libx264", "-preset",
                 "veryfast", "-crf", "23", "-movflags", "+faststart", str(vpath)],
                stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.cap_thread = threading.Thread(target=self._capture_loop, daemon=True)
        self.cap_thread.start()

    def _capture_loop(self) -> None:
        period = 1.0 / self.fps
        while not self.stop_capture.is_set():
            t0 = time.monotonic()
            try:
                out = subprocess.run(["grim", "-c", "-t", "ppm", "-"], env=self.base_env, capture_output=True,
                                     timeout=10).stdout
                if out:
                    img = parse_ppm(out)
                    with self.frame_lock:
                        self.frame = img
                        self.frame_t0 = t0
                        self.frame_seq += 1
                        self.frame_lock.notify_all()
                    if self.ffmpeg and self.ffmpeg.stdin:
                        try:
                            self.ffmpeg.stdin.write(out)
                        except (BrokenPipeError, ValueError):
                            self.ffmpeg = None
            except Exception:
                pass
            dt = time.monotonic() - t0
            if dt < period:
                time.sleep(period - dt)

    def fresh_frame(self, timeout: float = 5.0) -> Frame:
        """A frame whose capture started after this call."""
        t = time.monotonic()
        with self.frame_lock:
            self.frame_lock.wait_for(lambda: self.frame is not None and self.frame_t0 >= t, timeout)
            if self.frame is None:
                raise RuntimeError("no frame captured")
            return self.frame.copy()

    def mark(self, label: str) -> None:
        self.markers.append((time.monotonic() - self.t_start, label))

    def stop(self) -> None:
        self.stop_capture.set()
        try:
            if self.cap_thread is not None:
                self.cap_thread.join(timeout=5)
        except Exception:
            pass
        if self.ffmpeg and self.ffmpeg.stdin:
            try:
                self.ffmpeg.stdin.close()
                self.ffmpeg.wait(timeout=60)
            except Exception:
                self.ffmpeg.kill()
        try:
            if self.inj is not None:
                self.inj.close()
        except Exception:
            pass
        for p in reversed(self.procs):
            try:
                p.terminate()
                p.wait(timeout=3)
            except Exception:
                p.kill()
        shutil.rmtree(self.rt, ignore_errors=True)

    # -- dbus helpers ------------------------------------------------------------------------------------------
    def gdbus(self, args: Sequence[str], timeout: float = 5) -> tuple[int, str, str]:
        r = subprocess.run(["gdbus", *args], env=self.base_env, capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout.strip(), r.stderr.strip()


# ----------------------------------------------------------------------------------------------------------------
# Test context
# ----------------------------------------------------------------------------------------------------------------
class CheckFailed(Exception):
    pass


class CheckRecord(TypedDict):
    ok: bool
    msg: str
    detail: str


Status: TypeAlias = Literal["PASS", "FAIL", "ERROR", "SKIP"]


@dataclass
class Result:
    name: str
    group: str
    status: Status = "PASS"
    checks: list[CheckRecord] = field(default_factory=lambda: list[CheckRecord]())
    shots: list[tuple[str, str]] = field(default_factory=lambda: list[tuple[str, str]]())
    seconds: float = 0.0
    error: str = ""
    t_start: float = 0.0
    t_end: float = 0.0
    notes: list[str] = field(default_factory=lambda: list[str]())


# Settings the harness (or a scenario) writes into settings.xml. Values are the strings the file stores.
AppSettings = TypedDict("AppSettings", {
    "autosaveEnabled": str, "autoloadMostRecent": str, "autoloadPdfXoj": str, "disableAudio": str,
    "defaultSaveName": str, "showSidebar": str, "sidebarOnRight": str, "maximized": str, "mainWndWidth": str,
    "mainWndHeight": str, "selectedToolbar": str, "defaultViewModeAttributes": str, "themeVariant": str,
    "pluginEnabled": str, "latexSettings.globalTemplatePath": str, "latexSettings.sourceViewThemeId": str,
    "latexSettings.useExternalEditor": str, "latexSettings.externalEditorCmd": str,
}, total=False)


class T:
    """Context handed to every scenario; owns one app instance."""

    def __init__(self, sess: Session, name: str, group: str, shot_dir: Path, work_dir: Path) -> None:
        self.sess = sess
        self.res = Result(name, group)
        self.shot_dir = shot_dir
        self.work = work_dir
        shot_dir.mkdir(parents=True, exist_ok=True)
        work_dir.mkdir(parents=True, exist_ok=True)
        self.app: subprocess.Popen[bytes] | None = None
        self.app_log: IO[bytes] | None = None
        self.doc_path: Path = work_dir / "doc.xopp"
        self.mods_down: list[str] = []
        self._nshot = 0
        self.xdg = work_dir / "xdg"
        self.page_rect: Rect | None = None
        self.page_w: float | None = None
        self.last_before: Frame | None = None
        self.t_launch = 0.0
        self.layout = KEYBOARD

    # -- bookkeeping --------------------------------------------------------------------------------------------
    def check(self, cond: object, msg: str, detail: str = "") -> bool:
        ok = bool(cond)
        self.res.checks.append({"ok": ok, "msg": msg, "detail": detail})
        if not ok:
            self.res.status = "FAIL" if self.res.status != "ERROR" else "ERROR"
        return ok

    def note(self, msg: str) -> None:
        self.res.notes.append(msg)

    def snap(self, label: str = "shot", img: Frame | None = None) -> Path:
        img = self.sess.fresh_frame() if img is None else img
        self._nshot += 1
        p = self.shot_dir / f"{self._nshot:02d}-{re.sub(r'[^A-Za-z0-9_.-]+', '_', label)}.png"
        write_png(p, img)
        self.res.shots.append((label, str(p.relative_to(self.sess.art))))
        return p

    # -- app lifecycle ------------------------------------------------------------------------------------------
    def settings_xml(self, extra: AppSettings | None = None) -> str:
        props: dict[str, str] = {
            "autosaveEnabled": "false",
            "autoloadMostRecent": "false",
            "autoloadPdfXoj": "false",
            "disableAudio": "true",
            "defaultSaveName": "e2e",
            "showSidebar": "false",
            "maximized": "true",
        }
        if extra:
            props.update(cast(Mapping[str, str], extra))
        body = "\n".join(f'  <property name="{k}" value="{v}"/>' for k, v in props.items())
        return f'<?xml version="1.0" encoding="UTF-8"?>\n<settings>\n{body}\n</settings>\n'

    def launch(self, doc: str | Path | None = None, args: Sequence[str] = (), settings: AppSettings | None = None,
               wait: bool = True, extra_env: Mapping[str, str] | None = None, plugins: Sequence[str] | None = None,
               timeout: float = 40, keep_settings: bool = False, layout: Layout | None = None) -> subprocess.Popen[bytes]:
        """Start a fresh xournalpp with throw-away XDG dirs. Returns once the window is mapped.

        layout: toolbar layout to start with (default: the shipped "Keyboard" layout)."""
        for sub in ("config", "data", "cache", "state"):
            (self.xdg / sub).mkdir(parents=True, exist_ok=True)
        cfg = self.xdg / "config" / "xournalpp"
        cfg.mkdir(parents=True, exist_ok=True)
        s: AppSettings = {**(settings or {})}
        if plugins:
            s["pluginEnabled"] = ",".join(str(self.sess.build_dir / "plugins" / pl) for pl in plugins)
        self.layout = layout or KEYBOARD
        if layout is not None:
            s["selectedToolbar"] = layout.name
        if not keep_settings:
            (cfg / "settings.xml").write_text(self.settings_xml(s))
        env = dict(self.sess.base_env, XDG_CONFIG_HOME=str(self.xdg / "config"), XDG_DATA_HOME=str(self.xdg / "data"),
                   XDG_CACHE_HOME=str(self.xdg / "cache"), XDG_STATE_HOME=str(self.xdg / "state"),
                   GTK_A11Y="none", G_MESSAGES_DEBUG="", HOME=str(self.work / "home"))
        (self.work / "home").mkdir(exist_ok=True)
        if self.sess.renderer:
            env["GSK_RENDERER"] = self.sess.renderer
        env.update(extra_env or {})
        binary = str(self.sess.build_dir / "xournalpp")
        cmd = [binary, *args]
        if doc:
            cmd.append(str(doc))
            self.doc_path = Path(doc)
        self.app_log = open(self.work / "app.log", "wb")
        before = self.sess.fresh_frame()
        self.app = subprocess.Popen(cmd, env=env, cwd=str(self.work), stdout=self.app_log, stderr=subprocess.STDOUT)
        self.t_launch = time.monotonic()
        if wait:
            self.wait_window(before, timeout)
        return self.app

    def wait_window(self, baseline: Frame, timeout: float = 40) -> None:
        assert self.app is not None
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            if self.app.poll() is not None:
                raise RuntimeError(f"app exited early (code {self.app.returncode}); see {self.work / 'app.log'}")
            f = self.sess.fresh_frame()
            if frame_diff(baseline, f) > 100_000:  # a real window is mostly non-black
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("window did not appear")
        self.settle(timeout=10, quiet=0.4)
        self.sess.mark(self.res.name)

    def alive(self) -> bool:
        return self.app is not None and self.app.poll() is None

    def kill_app(self) -> None:
        if self.app and self.app.poll() is None:
            self.app.terminate()
            try:
                self.app.wait(timeout=5)
            except Exception:
                self.app.kill()
                self.app.wait()

    def wait_exit(self, timeout: float = 8) -> bool:
        assert self.app is not None
        try:
            self.app.wait(timeout=timeout)
            return True
        except subprocess.TimeoutExpired:
            return False

    # -- screen ---------------------------------------------------------------------------------------------------
    def frame(self) -> Frame:
        return self.sess.fresh_frame()

    def settle(self, timeout: float = 4.0, quiet: float = 0.25, max_diff: int = 30) -> Frame:
        """Wait until the screen stops changing for `quiet` seconds (caret blink tolerated via max_diff px)."""
        t0 = time.monotonic()
        prev = self.sess.fresh_frame()
        last_change = time.monotonic()
        while time.monotonic() - t0 < timeout:
            cur = self.sess.fresh_frame()
            if frame_diff(prev, cur) > max_diff:
                last_change = time.monotonic()
            elif time.monotonic() - last_change >= quiet:
                return cur
            prev = cur
        return prev

    def wait_for(self, pred: Callable[[], object], timeout: float = 8.0, interval: float = 0.1,
                 what: str = "condition") -> bool:
        """Poll `pred` until it is truthy (exceptions count as false). `what` only documents the call site."""
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            try:
                v = pred()
            except Exception:
                v = None
            if v:
                return True
            time.sleep(interval)
        return False

    def find_page(self, img: Frame | None = None) -> Rect | None:
        """Locate the page (white rectangle) in the canvas area. Returns (x0, y0, x1, y1), inclusive pixels."""
        img = self.frame() if img is None else img
        cv = img[CANVAS_Y0:CANVAS_Y1, CANVAS_X0:]       # skips the header bar, the status line and the colour palette
        white = (cv[..., 0] > 250) & (cv[..., 1] > 250) & (cv[..., 2] > 250)
        cols, rows = white.sum(axis=0), white.sum(axis=1)
        if cols.max() < 40:
            return None
        xs = (cols >= 0.5 * cols.max()).nonzero()[0]
        ys = (rows >= 0.5 * rows.max()).nonzero()[0]
        # a page taller than the viewport is clipped at the canvas edge
        self.page_rect = (int(xs.min()) + CANVAS_X0, int(ys.min()) + CANVAS_Y0,
                          int(xs.max()) + CANVAS_X0, int(ys.max()) + CANVAS_Y0)
        return self.page_rect

    def page(self, img: Frame | None = None) -> Rect:
        """find_page() that fails the scenario when no page is visible."""
        r = self.find_page(img)
        assert r is not None, "page not visible"
        return r

    def pt(self, x: float, y: float) -> Point:
        """Page coordinates (pt) -> screen pixel, assuming zoom 100% (1 px == 1 pt) and the cached page origin."""
        assert self.page_rect is not None, "no page located: call find_page() first"
        x0, y0 = self.page_rect[0], self.page_rect[1]
        return int(round(x0 + x * self.scale)), int(round(y0 + y * self.scale))

    @property
    def scale(self) -> float:
        if not self.page_rect or not self.page_w:
            return 1.0
        return (self.page_rect[2] - self.page_rect[0] + 1) / self.page_w

    def start(self, width: float = 800, height: float = 480, pages: int = 1, strokes: Sequence[StrokeSpec] = (),
              doc_name: str = "doc.xopp", pdf: str | Path | None = None, images: Sequence[ImageSpec] = (),
              settings: AppSettings | None = None, plugins: Sequence[str] | None = None, layout: Layout | None = None,
              keep_settings: bool = False) -> Path:
        """Fixture document + launch + locate page. The page fits the 1280x720 viewport at 100% zoom."""
        self.page_w = width
        p = self.fixture(doc_name, pages=pages, width=width, height=height, strokes=strokes, pdf=pdf, images=images)
        self.launch(p, settings=settings, plugins=plugins, layout=layout, keep_settings=keep_settings)
        self.park_pointer()
        self.settle()
        self.find_page()
        return p

    def park_pointer(self) -> None:
        self.move(*PARK)
        time.sleep(0.05)

    # -- input ----------------------------------------------------------------------------------------------------
    def move(self, x: float, y: float) -> None:
        self.sess.inject(f"m {int(x)} {int(y)}")

    def down(self, btn: str = "left") -> None:
        self.sess.inject(f"b {btn} 1")

    def up(self, btn: str = "left") -> None:
        self.sess.inject(f"b {btn} 0")

    def click(self, x: float, y: float, btn: str = "left", count: int = 1, gap: float = 0.06) -> None:
        self.move(x, y)
        time.sleep(0.03)
        for i in range(count):
            self.down(btn)
            time.sleep(0.03)
            self.up(btn)
            if i + 1 < count:
                time.sleep(gap)
        self.sess.inject("sync")

    def drag(self, pts: Sequence[tuple[float, float]], btn: str = "left", step: float = 4.0, delay: float = 0.008,
             hold_after: float = 0.05, mods: Sequence[str] = ()) -> int:
        """Press at pts[0], move along the polyline (interpolated every ~step px), release at the last point."""
        for m in mods:
            self.mod_down(m)
        x0, y0 = pts[0]
        self.move(x0, y0)
        time.sleep(0.04)
        self.down(btn)
        time.sleep(0.03)
        n_samples = 0
        cx, cy = x0, y0
        for (x1, y1) in pts[1:]:
            dist = max(abs(x1 - cx), abs(y1 - cy))
            n = max(1, int(dist / step))
            for i in range(1, n + 1):
                self.move(cx + (x1 - cx) * i / n, cy + (y1 - cy) * i / n)
                n_samples += 1
                time.sleep(delay)
            cx, cy = x1, y1
        time.sleep(hold_after)
        self.up(btn)
        for m in reversed(mods):
            self.mod_up(m)
        self.sess.inject("sync")
        self.settle(timeout=2, quiet=0.15)
        return n_samples

    def draw(self, pts_pt: Sequence[tuple[float, float]], btn: str = "left", step: float = 4.0, delay: float = 0.008,
             hold_after: float = 0.05, mods: Sequence[str] = ()) -> int:
        """drag() along a polyline given in page-point coordinates (see pt())."""
        return self.drag([self.pt(x, y) for x, y in pts_pt], btn=btn, step=step, delay=delay,
                         hold_after=hold_after, mods=mods)

    def scroll(self, dy: int = 0, dx: int = 0) -> None:
        if dy:
            self.sess.inject(f"s v {dy}")
        if dx:
            self.sess.inject(f"s h {dx}")
        self.sess.inject("sync")

    def key(self, name: str, mods: Sequence[str] = ()) -> None:
        """Tap a key, e.g. key('p'), key('s', ['ctrl']), key('Return')."""
        for m in mods:
            self.mod_down(m)
        self.sess.inject(f"k {name}")
        for m in reversed(mods):
            self.mod_up(m)
        self.sess.inject("sync")
        time.sleep(0.04)

    def combo(self, spec: str) -> None:
        """combo('ctrl+shift+p')"""
        parts = spec.split("+")
        mods, key = parts[:-1], parts[-1]
        self.key(key, mods)

    def mod_down(self, m: str) -> None:
        self.sess.inject(f"kd {MOD_KEYS[m.lower()]}")
        time.sleep(0.02)

    def mod_up(self, m: str) -> None:
        self.sess.inject(f"ku {MOD_KEYS[m.lower()]}")
        time.sleep(0.02)

    def type_path(self, path: str | Path) -> None:
        """Replace the whole content of the focused entry with `path` (select-all first)."""
        self.combo("ctrl+a")
        self.type(str(path))

    def type(self, text: str) -> None:
        self.sess.inject("type " + text)
        self.sess.inject("sync")
        time.sleep(0.05)

    # -- the chrome: bare keys, the command palette, pointer targets ----------------------------------------------
    def open_palette(self) -> None:
        """Ctrl+K and wait until the palette's search entry is on screen. Typing before that would send the text to
        the canvas, where bare keys select tools and colours."""
        self.settle(timeout=3, quiet=0.2)
        self.combo("ctrl+k")
        self.wait_for(self.palette_open, 5, what="command palette")
        self.settle(timeout=2, quiet=0.15)

    def command(self, query: str, settle: bool = True) -> None:
        """Run a menu command by name: Ctrl+K, type the query, Enter on the preselected best match."""
        self.open_palette()
        self.type(query)
        self.settle(timeout=2, quiet=0.2)
        self.key("Return")
        if settle:
            self.settle(timeout=3, quiet=0.2)

    def palette_open(self) -> bool:
        """The Ctrl+K palette's search entry (a light grey bar below the header bar) is on screen."""
        return count_color(region(self.frame(), 420, 70, 860, 86), PALETTE_ENTRY_RGB, tol=6) > 3000

    def tool(self, name: str) -> None:
        """Select a tool by its bare key (or, for tools without one, its accelerator or palette command)."""
        if name in TOOL_KEYS:
            self.key(TOOL_KEYS[name])
        elif name in TOOL_ACCELS:
            self.combo(TOOL_ACCELS[name])
        else:
            self.command(TOOL_COMMANDS[name], settle=False)
        self.settle(timeout=2, quiet=0.12)

    def select_tool(self, kind: str) -> None:
        """Select one of the selection tools: "rect", "region", "object", "smart", "ml_rect" or "ml_region"."""
        if kind in SELECT_ACCELS:
            self.combo(SELECT_ACCELS[kind])
        else:
            self.command(SELECT_COMMANDS[kind], settle=False)
        self.settle(timeout=2, quiet=0.12)

    def color(self, name: str) -> None:
        """Pick a palette colour with its number key (1..9, 0)."""
        self.key(str((COLORS.index(name) + 1) % 10))
        self.settle(timeout=2, quiet=0.12)

    def swatch(self, name: str) -> None:
        """Pick a palette colour by clicking its swatch in the floating palette."""
        self.click(*swatch_point(name))
        self.settle(timeout=2, quiet=0.12)
        self.park_pointer()

    def tb(self, name: str, btn: str = "left", count: int = 1) -> None:
        """Click a header bar button (tool strip, undo/redo, search, sidebar, main menu) of the active layout."""
        x, y = self.layout.strip[name]
        self.click(x, y, btn, count)
        time.sleep(0.08)

    def dropdown(self, group: str, item: str, arrow: str | None = None) -> None:
        """Open a tool strip dropdown arrow ("shape", "eraser") and click one of its popover entries."""
        self.tb(arrow or f"{group}_dd")
        self.settle(timeout=2, quiet=0.15)
        x, y = DROPDOWN[group][item]
        self.click(x, y)
        self.settle(timeout=2, quiet=0.15)
        self.park_pointer()

    def tool_active(self, name: str) -> bool:
        """True when the strip button shows the 'checked' pill (the pill's tint fills much of the button's box)."""
        x, y = self.layout.strip[name]
        return count_color(self.frame()[y - 17 : y + 18, x - 17 : x + 18], PILL_RGB, tol=30) > 150

    # -- documents ------------------------------------------------------------------------------------------------
    def save(self, timeout: float = 10, via: Literal["shortcut", "palette"] = "shortcut") -> bool:
        """Save in place. via='shortcut' presses Ctrl+S; via='palette' runs "Save" from the command palette."""
        before = self.doc_path.stat().st_mtime_ns if self.doc_path.exists() else 0
        if via == "palette":
            self.command("save", settle=False)
        else:
            self.combo("ctrl+s")

        def saved() -> bool:
            return self.doc_path.exists() and self.doc_path.stat().st_mtime_ns != before

        ok = self.wait_for(saved, timeout, what="save")
        if ok:
            # The blocking save job restores action sensitivity and canvas focus after writing the file.
            self.settle(quiet=0.5)
        return ok

    def doc(self) -> Doc:
        return read_xopp(self.doc_path)

    def fixture(self, name: str = "doc.xopp", pages: int = 1, width: float = 595.275590551181,
                height: float = 841.889763779528, bg: str = "solid:#ffffffff:plain",
                strokes: Sequence[StrokeSpec] = (), pdf: str | Path | None = None, layers: int = 1,
                images: Sequence[ImageSpec] = ()) -> Path:
        p = self.work / name
        write_xopp(p, pages=pages, width=width, height=height, bg=bg, strokes=strokes, pdf=pdf, layers=layers,
                   images=images)
        return p

    def quit_discard(self) -> None:
        """Ctrl+Q (the caller handles a 'save?' dialog)."""
        self.combo("ctrl+q")


# ----------------------------------------------------------------------------------------------------------------
# registry & runner
# ----------------------------------------------------------------------------------------------------------------
ScenarioFn: TypeAlias = Callable[[T], None]
SCENARIOS: list[tuple[str, str, ScenarioFn]] = []


def scenario(name: str, group: str = "core") -> Callable[[ScenarioFn], ScenarioFn]:
    """Register a scenario function `fn(t: T) -> None` under `name` (e.g. "pen.stroke_saved") in `group`."""

    def deco(fn: ScenarioFn) -> ScenarioFn:
        SCENARIOS.append((name, group, fn))
        return fn

    return deco


def run_scenario(sess: Session, name: str, group: str, fn: ScenarioFn, art: Path) -> Result:
    safe = name.replace("/", "_")
    t = T(sess, name, group, art / "shots" / safe, art / "work" / safe)
    t.res.t_start = time.monotonic() - sess.t_start
    t0 = time.monotonic()
    try:
        fn(t)
    except CheckFailed as e:
        t.check(False, str(e))
    except Exception as e:  # harness / infrastructure problem
        t.res.status = "ERROR"
        t.res.error = "".join(traceback.format_exception_only(type(e), e)).strip() + "\n" + traceback.format_exc()
    finally:
        try:
            if t.alive():
                try:
                    t.snap("final")
                except Exception:
                    pass
        except Exception:
            pass
        t.kill_app()
        if t.res.status == "PASS" and not t.res.checks:
            t.res.status = "ERROR"
            t.res.error = "scenario made no checks"
        t.res.seconds = time.monotonic() - t0
        t.res.t_end = time.monotonic() - sess.t_start
        # crash heuristic: look at the app log
        try:
            log = (t.work / "app.log").read_text(errors="replace")
            if re.search(r"Segmentation fault|SIGSEGV|core dumped|Gtk-ERROR|GLib-ERROR|assertion .* failed", log):
                t.res.notes.append("app.log contains crash/assertion markers")
        except Exception:
            pass
    return t.res

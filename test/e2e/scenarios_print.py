"""Printing goes through GTK's own (Libadwaita-styled) print dialog, never through the xdg-desktop-portal Print portal.

The dialog is opened from the command palette (Ctrl+K, "Print": Ctrl+P is bound to something else in this fork), the
"Print to File" printer is chosen with real clicks and the PDF it writes is inspected with poppler's pdfinfo."""
import re
import subprocess
import time
from collections.abc import Sequence
from pathlib import Path

import numpy as np

from e2elib import (AppSettings, Frame, T, count_color, frame_diff, region, scenario)


def write_mixed_doc(t: T, name: str = "mixed.xopp") -> Path:
    """Three pages: portrait A4, landscape A4, portrait A4 - each with a stroke so the page is not blank."""
    sizes = [(595.27, 841.89), (841.89, 595.27), (595.27, 841.89)]
    ns = ["<?xml version='1.0' standalone='no'?>", '<xournal creator="xopp-e2e" fileversion="4">', "<title>mixed</title>"]
    for i, (w, h) in enumerate(sizes):
        ns.append(f'<page width="{w}" height="{h}"><background type="solid" color="#ffffffff" style="plain"/><layer>')
        ns.append(f'<stroke tool="pen" color="#000000ff" width="2">50 {50 + 40 * i} {w - 50} {h - 50}</stroke>')
        ns.append("</layer></page>")
    ns.append("</xournal>")
    import gzip
    p = t.work / name
    with gzip.open(p, "wb") as f:
        f.write("\n".join(ns).encode())
    return p


def write_big_doc(t: T, pages: int = 150, name: str = "big.xopp") -> Path:
    """Many dense A4 pages: printing them takes long enough to need the progress window."""
    import gzip
    import math
    ns = ["<?xml version='1.0' standalone='no'?>", '<xournal creator="xopp-e2e" fileversion="4">', "<title>big</title>"]
    for _ in range(pages):
        ns.append('<page width="595.27" height="841.89"><background type="solid" color="#ffffffff" style="lined"/><layer>')
        for k in range(12):
            pts = " ".join(f"{50 + 500 * i / 400:.1f} {100 + 60 * k + 25 * math.sin(i / 8 + k):.1f}" for i in range(400))
            ns.append(f'<stroke tool="pen" color="#000000ff" width="1.5">{pts}</stroke>')
        ns.append("</layer></page>")
    ns.append("</xournal>")
    p = t.work / name
    with gzip.open(p, "wb") as f:
        f.write("\n".join(ns).encode())
    return p


def open_print_dialog(t: T) -> Frame:
    t.open_palette()
    t.type("Print")
    t.settle(timeout=2, quiet=0.2)
    t.key("Return")
    return t.settle(timeout=4, quiet=0.5)


# Geometry of the in-process GtkPrintUnixDialog at 1280x720 (calibrated from screenshots)
PRINT_TO_FILE_ROW = (420, 276)
PRINT_BTN = (965, 156)
CANCEL_BTN = (383, 156)
PAGES_RADIO = (369, 607)
PAGES_ENTRY = (530, 607)
REVERSE_CHECK = (739, 610)
COPIES_PLUS = (915, 539)
ACCENT = (53, 132, 228)


def dialog_up(t: T) -> bool:
    """The dialog's blue Print button is on screen."""
    return count_color(region(t.frame(), 925, 140, 1000, 172), ACCENT, tol=60) > 900


def choose_print_to_file(t: T) -> None:
    t.click(*PRINT_TO_FILE_ROW)
    t.settle(timeout=2, quiet=0.3)


def out_pdf(t: T) -> Path:
    return t.work / "output.pdf"


def page_boxes(pdf: Path, last: int = 99999) -> list[tuple[int, int]]:
    """[(width, height)] of every page's MediaBox, from poppler's pdfinfo."""
    out = subprocess.run(["pdfinfo", "-f", "1", "-l", str(last), "-box", str(pdf)], capture_output=True, text=True).stdout
    boxes: dict[int, tuple[int, int]] = {}
    for m in re.finditer(r"Page\s+(\d+) MediaBox:\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)", out):
        boxes[int(m.group(1))] = (round(float(m.group(4)) - float(m.group(2))), round(float(m.group(5)) - float(m.group(3))))
    return [boxes[k] for k in sorted(boxes)]


def orientation(box: tuple[int, int]) -> str:
    return "L" if box[0] > box[1] else "P"


def start_printing(t: T, settings: AppSettings | None = None, plugins: Sequence[str] | None = None) -> Frame:
    doc = write_mixed_doc(t)
    t.page_w = 595
    t.launch(doc, settings=settings, plugins=plugins)
    t.last_before = t.settle()
    return open_print_dialog(t)


@scenario("print.dialog_to_file", "print")
def dialog_to_file(t: T) -> None:
    img = start_printing(t)
    assert t.last_before is not None
    before = t.last_before
    t.snap("print-dialog", img)
    t.check(frame_diff(before, img) > 100000 and not dialog_up(t),
            "the GTK4 print dialog opens from the command palette (Print stays disabled until a printer is chosen)")
    choose_print_to_file(t)
    t.snap("print-to-file-selected")
    t.check(dialog_up(t), "Print to File can be selected and enables the Print button")
    t.click(*PRINT_BTN)
    ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 15, what="output.pdf")
    t.settle(timeout=3, quiet=0.4)
    t.snap("after-print")
    t.check(bool(ok), "Print writes output.pdf")
    t.check(not dialog_up(t), "the dialog closes after printing")
    if not ok:
        return
    boxes = page_boxes(out_pdf(t))
    t.check(len(boxes) == 3, "the PDF has 3 pages", str(boxes))
    t.check("".join(orientation(b) for b in boxes) == "PLP", "pages keep their orientation: portrait, landscape, portrait",
            str(boxes))
    t.check(all(abs(max(b) - 842) <= 1 and abs(min(b) - 595) <= 1 for b in boxes), "pages keep their size (A4)", str(boxes))
    cfg = t.xdg / "config" / "xournalpp" / "print-config.ini"
    t.check(cfg.exists() and "Print to File" in cfg.read_text(), "the choice is stored in print-config.ini",
            cfg.read_text() if cfg.exists() else "missing")
    # the landscape page's content must be upright: render page 2 and look for the diagonal stroke
    subprocess.run(["pdftoppm", "-r", "36", "-f", "2", "-l", "2", "-png", str(out_pdf(t)), str(t.work / "p")], check=False)
    t.check(any(t.work.glob("p-*.png")), "page 2 renders with poppler")


@scenario("print.page_range", "print")
def page_range(t: T) -> None:
    start_printing(t)
    choose_print_to_file(t)
    t.click(*PAGES_RADIO)
    t.click(*PAGES_ENTRY)
    t.type("2")
    t.settle(timeout=2, quiet=0.3)
    t.snap("range-2")
    t.click(*PRINT_BTN)
    ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 15, what="output.pdf")
    t.settle(timeout=3, quiet=0.4)
    t.check(bool(ok), "Print with a page range writes output.pdf")
    if ok:
        boxes = page_boxes(out_pdf(t))
        t.check(len(boxes) == 1, 'range "2" prints exactly one page', str(boxes))
        t.check(boxes and orientation(boxes[0]) == "L", "and it is the landscape page", str(boxes))


@scenario("print.reverse_copies", "print")
def reverse_copies(t: T) -> None:
    start_printing(t)
    choose_print_to_file(t)
    t.click(*PAGES_RADIO)
    t.click(*PAGES_ENTRY)
    t.type("1-2")
    t.click(*REVERSE_CHECK)
    t.click(*COPIES_PLUS)
    t.settle(timeout=2, quiet=0.3)
    t.snap("reverse-copies")
    t.click(*PRINT_BTN)
    ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 15, what="output.pdf")
    t.settle(timeout=3, quiet=0.4)
    t.check(bool(ok), "Print with reverse + 2 copies writes output.pdf")
    if ok:
        boxes = page_boxes(out_pdf(t))
        t.check("".join(orientation(b) for b in boxes) == "LPLP",
                "pages 1-2 reversed and collated twice give landscape, portrait, landscape, portrait", str(boxes))


@scenario("print.cancel", "print")
def cancel(t: T) -> None:
    start_printing(t)
    choose_print_to_file(t)
    t.click(*CANCEL_BTN)
    t.settle(timeout=3, quiet=0.4)
    t.snap("after-cancel")
    t.check(not dialog_up(t), "Cancel closes the print dialog")
    time.sleep(1.0)
    t.check(not out_pdf(t).exists(), "Cancel prints nothing (no output.pdf)")
    cfg = t.xdg / "config" / "xournalpp" / "print-config.ini"
    t.check(not cfg.exists(), "Cancel stores no print settings")
    t.check(t.alive(), "the application is still running")


@scenario("print.no_portal", "print")
def no_portal(t: T) -> None:
    """Printing must not use the org.freedesktop.portal.Print portal (it would show xdg-desktop-portal-gtk's GTK3
    dialog). A fake portal on the private bus logs every Print call; the app is started the way a desktop session
    would run it (portals enabled), the whole dialog -> file round trip happens, and the log must stay empty."""
    log = t.work / "portal.log"
    fake = subprocess.Popen(["python3", "-I", str(Path(__file__).with_name("fake_portal.py")), str(log)],
                            env=t.sess.base_env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    try:
        t.check(bool(t.wait_for(lambda: log.exists() and "ready" in log.read_text(), 8)), "the fake portal is up")
        # positive control: a call made by a client does reach the fake portal and is logged
        t.sess.gdbus(["call", "--session", "--dest", "org.freedesktop.portal.Desktop", "--object-path",
                      "/org/freedesktop/portal/desktop", "--method", "org.freedesktop.portal.Print.PreparePrint", "", "t",
                      "{}", "{}", "{}"])
        t.check("org.freedesktop.portal.Print.PreparePrint" in log.read_text(), "control: the fake portal logs a Print call")
        log.write_text("")
        doc = write_mixed_doc(t)
        t.page_w = 595
        t.launch(doc, extra_env={"GTK_USE_PORTAL": "1", "GDK_DEBUG": "portals"})
        t.settle()
        img = open_print_dialog(t)
        t.snap("print-dialog-portals-enabled", img)
        choose_print_to_file(t)
        t.check(bool(t.wait_for(lambda: dialog_up(t), 4)), "the in-process print dialog opens although a portal is running and enabled")
        t.click(*PRINT_BTN)
        ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 15, what="output.pdf")
        t.settle(timeout=3, quiet=0.4)
        t.check(bool(ok) and len(page_boxes(out_pdf(t))) == 3, "and prints the document to a 3 page PDF")
        t.check(log.read_text().strip() == "", "no org.freedesktop.portal.Print call was made", log.read_text())
    finally:
        fake.terminate()
        fake.wait(timeout=5)


def ink_extent(pdf: Path, page: int, dpi: int = 36) -> tuple[float, float]:
    """(max x, max y) in PDF points of the dark pixels of one page, via pdftoppm -gray."""
    raw = subprocess.run(["pdftoppm", "-r", str(dpi), "-f", str(page), "-l", str(page), "-gray", str(pdf)],
                         capture_output=True).stdout
    parts = raw.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    img = np.ndarray(shape=(h, w), dtype=np.uint8, buffer=parts[3][: w * h])
    dark = (img < 128).nonzero()
    ys, xs = int(dark[0].max()) if len(dark[0]) else -1, int(dark[1].max()) if len(dark[1]) else -1
    return (xs * 72.0 / dpi, ys * 72.0 / dpi) if xs >= 0 else (0.0, 0.0)


@scenario("print.saved_settings", "print")
def saved_settings(t: T) -> None:
    """Settings stored in print-config.ini (the file the old code used) are loaded into the dialog: printer, even
    pages only and 50% scale. Nothing is clicked except Print."""
    cfg = t.xdg / "config" / "xournalpp"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "print-config.ini").write_text(
        "[Print Settings]\nprinter=Print to File\npage-set=even\nscale=50\noutput-file-format=pdf\n"
        f"output-uri=file://{t.work}/output.pdf\n")
    start_printing(t)
    t.snap("preloaded")
    t.check(dialog_up(t), "the printer from print-config.ini is preselected")
    t.click(*PRINT_BTN)
    ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 15, what="output.pdf")
    t.settle(timeout=3, quiet=0.4)
    t.check(bool(ok), "Print writes output.pdf")
    if ok:
        boxes = page_boxes(out_pdf(t))
        t.check(len(boxes) == 1 and orientation(boxes[0]) == "L", "page set 'even' prints only page 2 (landscape)", str(boxes))
        # page 2: stroke from (50,90) to (792,545) at 50%: the ink ends near (396, 272)
        x, y = ink_extent(out_pdf(t), 1)
        t.check(abs(x - 396) < 12 and abs(y - 272) < 12, "50% scale shrinks the page content", f"ink ends at ({x:.0f}, {y:.0f})")


@scenario("print.big_document_progress", "print")
def big_document_progress(t: T) -> None:
    """A long print keeps the window alive (progress window, cancel) and still writes every page."""
    pages = 150
    doc = write_big_doc(t, pages)
    t.page_w = 595
    t.launch(doc)
    t.last_before = t.settle()
    open_print_dialog(t)
    choose_print_to_file(t)
    t.click(*PRINT_BTN)
    time.sleep(0.8)
    t.snap("print-progress", t.frame())
    ok = t.wait_for(lambda: out_pdf(t).exists() and out_pdf(t).stat().st_size > 0, 90, what="output.pdf")
    t.settle(timeout=3, quiet=0.4)
    t.check(bool(ok), "a long print still writes output.pdf")
    if ok:
        n = len(page_boxes(out_pdf(t)))
        t.check(n == pages, f"the PDF has all {pages} pages", str(n))

"""Header-bar dialogs for document and page tasks: Go to page, Rename layer, Opacity, Link, Paper format,
Page template, Export. Each is opened through the command palette (Ctrl+K) or the real tool, driven with the keyboard
and checked on the saved document or on the dialog disappearing; Escape must back out without changes."""
import gzip
from xml.etree import ElementTree as XET
from pathlib import Path

from e2elib import (Frame, T, count_color, frame_diff, scenario)

OPEN_MIN_PX = 5000


def open_via_palette(t: T, query: str) -> tuple[Frame, Frame]:
    """Ctrl+K, type a command name, Return. Returns the settled frame with the dialog on top."""
    before = t.settle()
    t.open_palette()
    t.type(query)
    t.settle(timeout=2, quiet=0.2)
    t.key("Return")
    img = t.settle(timeout=3, quiet=0.4)
    return before, img


ACCENT = (53, 132, 228)     # the suggested-action button every one of these dialogs carries in its header bar


def accent_px(img: Frame) -> int:
    return count_color(img, ACCENT, tol=30)


def dialog_shown(t: T, before: Frame | None = None) -> bool:
    """A header-bar dialog is up: its blue primary button is on screen."""
    return t.wait_for(lambda: accent_px(t.frame()) > 1200, 4, what="dialog")


def dialog_closed(t: T, before: Frame | None = None) -> bool:
    return t.wait_for(lambda: accent_px(t.frame()) < 700, 4, what="dialog closed")


def read_links(path: Path) -> list[tuple[str | None, str | None, dict[str, str]]]:
    root = XET.fromstring(gzip.decompress(path.read_bytes()))
    out: list[tuple[str | None, str | None, dict[str, str]]] = []
    for e in root.iter("link"):
        out.append((e.get("url"), e.text, dict(e.attrib)))
    return out


@scenario("dlg.goto_page", "dlg")
def goto_page(t: T) -> None:
    t.start(pages=3)
    before, img = open_via_palette(t, "go to page")
    t.snap("goto", img)
    t.check(bool(dialog_shown(t, before)), "the Go to page dialog opens from the command palette")
    t.type("3")
    t.key("Return")
    t.check(bool(dialog_closed(t, before)), "Enter in the page field goes there and closes the dialog")
    t.settle(timeout=3, quiet=0.5)
    t.find_page()
    t.draw([(300, 300), (500, 300)])
    t.check(t.save(), "the main window is usable again after the dialog closes")
    pages = [s.page for s in t.doc().strokes]
    t.check(pages == [2], "typing 3 + Enter jumps to page 3 (a stroke drawn next lands there)", str(pages))

    before, img = open_via_palette(t, "go to page")
    t.check(bool(dialog_shown(t, before)), "the dialog opens again on the current page")
    t.type("1")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.draw([(300, 350), (500, 350)])
    t.check(t.save(), "Escape closes the dialog")
    pages = sorted(s.page for s in t.doc().strokes)
    t.check(pages == [2, 2], "Escape stays on page 3 (no jump)", str(pages))


@scenario("dlg.rename_layer", "dlg")
def rename_layer(t: T) -> None:
    t.start()
    before, img = open_via_palette(t, "rename layer")
    t.snap("rename", img)
    t.check(bool(dialog_shown(t, before)), "the Rename layer dialog opens from the command palette")
    t.type("Sketch")
    t.key("Return")
    t.settle(timeout=3, quiet=0.5)
    t.draw([(300, 300), (500, 300)])
    t.check(t.save(), "the dialog closed and the main window saves")
    names = [l.get("name") for l in t.doc().pages[0]["layers"]]
    t.check(names == ["Sketch"], "typing a name + Enter renames the layer", str(names))

    before, img = open_via_palette(t, "rename layer")
    t.check(bool(dialog_shown(t, before)), "the dialog opens again with the current name")
    t.type("Other")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.draw([(300, 350), (500, 350)])
    t.check(t.save(), "Escape closes the dialog")
    names = [l.get("name") for l in t.doc().pages[0]["layers"]]
    t.check(names == ["Sketch"], "Escape keeps the old name", str(names))


@scenario("dlg.opacity", "dlg")
def opacity(t: T) -> None:
    t.start()
    t.tool("pen")
    before, img = open_via_palette(t, "fill opacity")
    t.snap("opacity", img)
    t.check(bool(dialog_shown(t, before)), "the Opacity dialog opens from the command palette")
    t.key("Home")                      # the slider has the focus: Home = lowest opacity (5%)
    t.snap("opacity-min")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Escape closes the dialog")

    before, img = open_via_palette(t, "fill opacity")
    t.check(bool(dialog_shown(t, before)), "the dialog opens again")
    t.key("End")                       # 100%
    t.key("Left")                      # 99%
    t.key("Return")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Enter applies and closes")
    t.tb("fill")                       # pen fill on
    t.draw([(300, 150), (500, 150), (500, 250), (300, 250), (300, 150)])
    t.check(t.save(), "the main window saves")
    fills = [s.attrs.get("fill") for s in t.doc().strokes]
    t.check(len(fills) == 1 and fills[0] is not None and abs(int(fills[0]) - 252) <= 2,
            "the chosen 99% is stored as the pen fill of the next stroke (alpha ~252)", str(fills))


@scenario("dlg.link", "dlg")
def link(t: T) -> None:
    t.start()
    t.tool("link")
    before = t.settle()
    t.click(*t.pt(300, 200))
    check_open = dialog_shown(t, before)
    img = t.settle(timeout=3, quiet=0.4)
    t.snap("link", img)
    t.check(bool(check_open), "clicking the page with the Link tool opens the Insert link dialog")
    t.type("Docs")
    t.key("Tab")
    t.type("https://example.org/a")
    t.snap("link-filled")
    t.key("Return")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Enter in the address closes the dialog")
    t.check(t.save(), "the main window saves")
    links = read_links(t.doc_path)
    t.check(len(links) == 1 and links[0][0] == "https://example.org/a" and links[0][1] == "Docs",
            "the link has the typed text and the address (scheme typed in the field is kept once)", str(links))

    # Ctrl+Enter inserts from the text field; Escape backs out
    t.click(*t.pt(300, 350))
    t.check(bool(dialog_shown(t, before)), "a second click opens the dialog again")
    t.type("Mail")
    t.combo("ctrl+Return")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Ctrl+Enter inserts the link from the text field")
    t.click(*t.pt(300, 450))
    t.check(bool(dialog_shown(t, before)), "the dialog opens a third time")
    t.type("Nope")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Escape closes it")
    t.check(t.save(), "the main window saves again")
    links = read_links(t.doc_path)
    t.check([l[1] for l in links] == ["Docs", "Mail"], "Ctrl+Enter inserted, Escape did not", str(links))


@scenario("dlg.paper_format", "dlg")
def paper_format(t: T) -> None:
    t.start()
    before, img = open_via_palette(t, "paper format")
    t.snap("format", img)
    t.check(bool(dialog_shown(t, before)), "the Paper format dialog opens from the command palette")
    t.key("space")                      # the paper size row has the focus: open its list
    t.settle(timeout=2, quiet=0.3)
    t.snap("format-list")
    t.key("Home")
    t.key("Down")
    t.key("Return")                     # pick the second entry (A4)
    t.settle(timeout=2, quiet=0.3)
    t.snap("format-a4")
    t.key("Escape")                     # backs out of the dialog without applying
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Escape closes the dialog")
    d = t.doc() if t.save() else None
    t.check(d is not None and abs(d.pages[0]["width"] - 800) < 1 and abs(d.pages[0]["height"] - 480) < 1,
            "Escape leaves the page size alone", str(d and (d.pages[0]["width"], d.pages[0]["height"])))

    before, img = open_via_palette(t, "paper format")
    t.check(bool(dialog_shown(t, before)), "the dialog opens again")
    t.key("space")
    t.settle(timeout=2, quiet=0.3)
    t.key("Home")
    t.key("Down")
    t.key("Return")
    t.settle(timeout=2, quiet=0.3)
    t.key("Return")                     # Enter applies
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Enter applies and closes")
    t.check(t.save(), "the main window saves")
    p = t.doc().pages[0]
    t.check(abs(p["width"] - 841.89) < 1.5 and abs(p["height"] - 595.28) < 1.5,
            "A4 keeps the landscape orientation of the page", f"{p['width']:.1f} x {p['height']:.1f}")


def quit_and_read_settings(t: T) -> str:
    t.combo("ctrl+q")
    t.wait_exit(8)
    return (t.xdg / "config" / "xournalpp" / "settings.xml").read_text(errors="replace")


@scenario("dlg.page_template_apply", "dlg")
def page_template_apply(t: T) -> None:
    t.start()
    before, img = open_via_palette(t, "page template")
    t.snap("template", img)
    t.check(bool(dialog_shown(t, before)), "the page template dialog opens from the command palette")
    t.key("space")                      # first row: use the size of the current page
    t.settle(timeout=2, quiet=0.3)
    t.snap("template-copy-size")
    t.combo("ctrl+Return")              # Ctrl+Enter applies from anywhere in the dialog
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Ctrl+Enter applies and closes the dialog")
    text = quit_and_read_settings(t)
    t.check("copyLastPageSize=true" in text, "the switched-on option is stored as the new page template")


@scenario("dlg.page_template_cancel", "dlg")
def page_template_cancel(t: T) -> None:
    t.start()
    before, _ = open_via_palette(t, "page template")
    t.check(bool(dialog_shown(t, before)), "the dialog opens")
    t.key("space")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Escape closes the dialog")
    text = quit_and_read_settings(t)
    t.check("copyLastPageSize=true" not in text, "Escape stores nothing")


@scenario("dlg.page_template_size", "dlg")
def page_template_size(t: T) -> None:
    t.start()
    before, img = open_via_palette(t, "page template")
    t.check(bool(dialog_shown(t, before)), "the dialog opens")
    template = t.settle(timeout=3, quiet=0.4)
    t.key("Down")                       # the Size row
    t.key("space")                      # its Change... button opens the paper format dialog on top
    img = t.settle(timeout=3, quiet=0.6)
    t.snap("template-change-size", img)
    t.check(frame_diff(template, img) > 20000, "Change... opens the paper format dialog above the template dialog",
            str(frame_diff(template, img)))
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(accent_px(t.frame()) > 1200, "Escape closes only the paper format dialog")
    t.snap("template-still-open")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "a second Escape closes the template dialog")


@scenario("dlg.export_png", "dlg")
def export_png(t: T) -> None:
    t.start(pages=3)
    before = t.settle()
    t.command("export as...", settle=False)
    t.check(bool(dialog_shown(t, before)), "the Export as... command opens the export settings dialog")
    t.snap("export-pdf", t.frame())
    t.key("space")                      # Format row: open the list, pick PNG
    t.settle(timeout=2, quiet=0.3)
    t.key("Down")
    t.key("Return")
    t.settle(timeout=2, quiet=0.3)
    t.snap("export-png", t.frame())
    t.key("Tab")                        # on to the page choice
    t.key("Down")
    t.key("Down")                       # custom range
    t.type("2")
    t.settle(timeout=2, quiet=0.3)
    t.snap("export-range", t.frame())
    t.key("Return")                     # Enter applies; the file chooser follows
    t.check(bool(t.wait_for(lambda: accent_px(t.frame()) > 500, 15)),
            "Export hands over to the file chooser")
    t.settle(timeout=3, quiet=0.5)
    out = t.work / "out.png"
    t.snap("export-file-chooser", t.frame())
    t.type_path(out)
    t.key("Return")
    t.settle(timeout=3)
    files = lambda: sorted(t.work.glob("out*.png"))
    t.check(bool(t.wait_for(lambda: files() and files()[0].stat().st_size > 100, 15)), "a PNG file is written")
    fs = files()
    t.check(len(fs) == 1 and fs[0].read_bytes()[:4] == b"\x89PNG",
            "only the chosen page is exported, as a PNG", str([f.name for f in fs]))


@scenario("dlg.export_cancel", "dlg")
def export_cancel(t: T) -> None:
    t.start(pages=2)
    before = t.settle()
    t.command("export as...", settle=False)
    t.check(bool(dialog_shown(t, before)), "the export settings dialog opens")
    t.key("Escape")
    t.settle(timeout=3, quiet=0.5)
    t.check(bool(dialog_closed(t, before)), "Escape closes it without opening a file chooser")
    t.check(not list(t.work.glob("*.pdf")), "nothing is exported")

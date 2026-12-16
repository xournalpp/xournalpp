"""The LaTeX editor dialogs (internal GtkSourceView editor and external-editor variant).

Opened the way a user does: pick the LaTeX tool with M and click on the page. The result is read from the saved .xopp.
"""
import gzip
import stat
import time
from pathlib import Path
from xml.etree import ElementTree as XET
from xml.etree.ElementTree import Element

from e2elib import (Frame, Rect, T, frame_diff, region, scenario)

# The dialog is the only thing on screen once it is open: header bar on top, preview card, editor.
SCREEN = (0, 0, 1280, 720)


def teximages(t: T) -> list[Element]:
    raw = t.doc_path.read_bytes()
    try:
        raw = gzip.decompress(raw)
    except OSError:
        pass
    return XET.fromstring(raw).findall(".//teximage")


def open_dialog(t: T, x: float = 200, y: float = 150) -> Frame:
    """LaTeX tool, click on the page (page coordinates), wait for the dialog to take over the screen."""
    before = t.settle()
    t.key("m")
    t.settle(timeout=2, quiet=0.15)
    t.click(*t.pt(x, y))
    t.wait_for(lambda: frame_diff(before, t.frame()) > 20000, 6, what="LaTeX dialog")
    return t.settle(timeout=6, quiet=0.6)


def compiled(t: T, timeout: float = 15) -> Frame:
    """Wait until the first/last compilation is done: the screen stops changing for a while (pdflatex takes ~1 s)."""
    time.sleep(1.0)
    return t.settle(timeout=timeout, quiet=1.0)


def save_and_read(t: T) -> list[Element]:
    t.combo("ctrl+s")
    time.sleep(1.5)
    t.settle(quiet=0.5)
    return teximages(t)


def canvas(img: Frame) -> Frame:
    """The page area right of the click point: unaffected by the tool highlight in the toolbars and the I-beam."""
    return region(img, 330, 110, 1280, 650)


def dark_pixels(img: Frame, box: Rect) -> int:
    x0, y0, x1, y1 = box
    sub = region(img, x0, y0, x1, y1)
    return int((sub.sum(axis=2) < 200).sum())


@scenario("dialogs.latex_insert_with_keyboard", "dialogs")
def latex_insert(t: T) -> None:
    t.start()
    page = t.frame()
    open_img = open_dialog(t)
    t.snap("open")
    t.check(frame_diff(page, open_img) > 20000, "the Insert LaTeX dialog opens from a click with the LaTeX tool")
    # the editor has focus and the default formula is preselected: typing replaces it
    t.type("a^2+b^2")
    typed = compiled(t)
    t.snap("typed")
    t.check(frame_diff(open_img, typed) > 1500, "the preview and the editor update while typing")
    t.combo("ctrl+Return")
    t.settle(timeout=4, quiet=0.5)
    t.snap("inserted")
    texs = save_and_read(t)
    t.check(len(texs) == 1, "Ctrl+Enter inserts one TeX image", f"found {len(texs)}")
    t.check(texs and texs[0].get("text") == "a^2+b^2", "with the typed formula",
            str(texs[0].attrib.get("text")) if texs else "")


@scenario("dialogs.latex_escape_cancels", "dialogs")
def latex_escape(t: T) -> None:
    t.start()
    t.park_pointer()
    page = t.settle()
    open_dialog(t)
    t.type("x^3")
    compiled(t)
    t.key("Escape")
    t.park_pointer()
    after = t.settle(timeout=4, quiet=0.5)
    t.snap("after-escape")
    t.check(frame_diff(canvas(page), canvas(after)) < 400, "Escape closes the dialog and the page looks as before",
            f"diff={frame_diff(canvas(page), canvas(after))}")
    t.check(not teximages(t) if t.doc_path.exists() else True, "nothing was inserted")
    t.combo("ctrl+s")
    time.sleep(1.0)
    t.check(len(teximages(t)) == 0, "the saved document has no TeX image")


@scenario("dialogs.latex_edit_update_and_errors", "dialogs")
def latex_edit(t: T) -> None:
    t.start()
    open_dialog(t)
    t.type("x^2")
    compiled(t)
    t.combo("ctrl+Return")
    t.settle(timeout=4, quiet=0.5)
    # Edit the formula that now sits under the click point
    t.key("Escape")  # leave the selection
    t.settle(timeout=2, quiet=0.2)
    before = t.frame()
    t.key("m")
    t.settle(timeout=2, quiet=0.15)
    t.click(*t.pt(200 + 6, 150 + 6))
    t.wait_for(lambda: frame_diff(before, t.frame()) > 20000, 6, what="edit dialog")
    edit_img = compiled(t)
    t.snap("edit-existing")
    # an invalid formula: the notice shows, Insert is disabled (Ctrl+Enter does nothing)
    t.combo("ctrl+a")
    t.type("\\frac{")
    err = compiled(t)
    t.snap("invalid")
    t.check(frame_diff(edit_img, err) > 1500, "an invalid formula changes the dialog (error notice, dimmed preview)")
    t.combo("ctrl+Return")
    still = t.settle(timeout=3, quiet=0.5)
    t.check(frame_diff(err, still) < 400, "Ctrl+Enter does not insert an invalid formula")
    # the command output is folded away until asked for
    t.combo("ctrl+shift+o")
    out = t.settle(timeout=3, quiet=0.5)
    t.snap("command-output")
    t.check(frame_diff(err, out) > 3000, "Ctrl+Shift+O reveals the command output")
    # fix the formula and update
    t.combo("ctrl+a")
    t.type("y^3")
    compiled(t)
    t.combo("ctrl+Return")
    t.settle(timeout=4, quiet=0.5)
    texs = save_and_read(t)
    t.check(len(texs) == 1, "Update replaces the formula instead of adding a second one", f"found {len(texs)}")
    t.check(texs and texs[0].get("text") == "y^3", "with the new text")


@scenario("dialogs.latex_update_without_changes", "dialogs")
def latex_update_unchanged(t: T) -> None:
    """Opening an existing formula is not a compilation: Update works at once, without a re-render."""
    t.start()
    open_dialog(t)
    t.type("z^4")
    compiled(t)
    t.combo("ctrl+Return")
    t.settle(timeout=4, quiet=0.5)
    t.key("Escape")
    t.settle(timeout=2, quiet=0.2)
    before = t.frame()
    t.key("m")
    t.settle(timeout=2, quiet=0.15)
    t.click(*t.pt(200 + 6, 150 + 6))
    t.wait_for(lambda: frame_diff(before, t.frame()) > 20000, 6, what="edit dialog")
    opened = t.settle(timeout=3, quiet=0.4)
    t.snap("edit-opened")
    t.combo("ctrl+Return")
    closed = t.settle(timeout=3, quiet=0.4)
    t.check(frame_diff(opened, closed) > 20000, "Ctrl+Enter updates an existing formula without recompiling")
    texs = save_and_read(t)
    t.check(len(texs) == 1 and texs[0].get("text") == "z^4", "the formula is unchanged and not duplicated")


def write_editor_script(t: T, name: str, body: str) -> Path:
    path = t.work / name
    path.write_text("#!/bin/sh\n" + body + "\n")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


@scenario("dialogs.latex_external_editor", "dialogs")
def latex_external(t: T) -> None:
    # A scripted "editor": writes a formula into the file it is given and exits right away
    script = write_editor_script(t, "fake-editor.sh", 'printf "c^2" > "$1"')
    t.start(settings={"latexSettings.useExternalEditor": "true",
                      "latexSettings.externalEditorCmd": str(script)})
    open_dialog(t)
    t.snap("open")
    compiled(t)
    t.snap("after-editor")
    t.combo("ctrl+Return")
    t.settle(timeout=4, quiet=0.5)
    texs = save_and_read(t)
    t.check(len(texs) == 1, "the external-editor dialog inserts the formula written by the editor", f"found {len(texs)}")
    t.check(texs and texs[0].get("text") == "c^2", "with the editor's text")


@scenario("dialogs.latex_external_editor_escape", "dialogs")
def latex_external_escape(t: T) -> None:
    # An editor that stays open: Escape must still close the dialog and insert nothing
    script = write_editor_script(t, "slow-editor.sh", 'sleep 30')
    t.start(settings={"latexSettings.useExternalEditor": "true",
                      "latexSettings.externalEditorCmd": str(script)})
    t.park_pointer()
    page = t.settle()
    open_dialog(t)
    t.snap("waiting-for-editor")
    t.key("Escape")
    t.park_pointer()
    after = t.settle(timeout=4, quiet=0.5)
    t.check(frame_diff(canvas(page), canvas(after)) < 400, "Escape closes the dialog while the editor is still running")
    t.combo("ctrl+s")
    time.sleep(1.0)
    t.check(len(teximages(t)) == 0, "nothing was inserted")


@scenario("dialogs.latex_editor_follows_dark_style", "dialogs")
def latex_dark(t: T) -> None:
    # A saved light scheme ("classic") is shown in its dark variant when the app is dark, so the editor is not a
    # bright white box inside a dark dialog; the preview keeps the page's white so the formula reads as on paper
    t.start(settings={"themeVariant": "forceDark", "latexSettings.sourceViewThemeId": "classic"})
    img = open_dialog(t)
    t.type("y^2")
    img = compiled(t)
    t.snap("dark")
    editor = region(img, 380, 480, 950, 650)
    t.check(editor.mean() < 110, "the TeX editor uses a dark scheme in dark mode", f"mean={editor.mean():.0f}")
    preview = region(img, 380, 160, 950, 380)
    t.check(preview.mean() > 200, "the formula preview stays white like the page", f"mean={preview.mean():.0f}")

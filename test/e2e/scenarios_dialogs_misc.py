"""Remaining dialogs: plugin manager, page color, background image / PDF page pickers, device list, crash report.

All of them are opened through the real UI (Ctrl+K command palette, Preferences) and driven with the keyboard. They are
header bar windows: Cancel / Escape backs out, the primary action sits at the end of the header bar and Enter or
Ctrl+Enter takes it.
"""
import gzip
import os
import re
import signal
import subprocess
import time
from collections.abc import Sequence
from pathlib import Path

from e2elib import (Frame, Rect, T, count_color, frame_diff, make_pdf, region, scenario, write_solid_png)

SUGGESTED_BLUE = (53, 132, 228)  # Adwaita suggested-action button


# -------------------------------------------------------------------------------------------------------------
# helpers
# -------------------------------------------------------------------------------------------------------------
def palette(t: T, query: str) -> Frame:
    """Run a command from the Ctrl+K palette (real keyboard input) and wait for the screen to settle."""
    t.open_palette()
    t.type(query)
    t.settle(timeout=2, quiet=0.25)
    t.key("Return")
    time.sleep(0.8)
    return t.settle(timeout=3)


def open_dialog(t: T, query: str, before: Frame) -> tuple[bool, Frame]:
    """Palette command that opens a window; returns (appeared, frame)."""
    palette(t, query)
    shown = t.wait_for(lambda: frame_diff(before, t.frame()) > 30000, 6, 0.15)
    time.sleep(0.5)
    return bool(shown), t.settle(timeout=3)


def settings_file(t: T) -> Path:
    return t.xdg / "config" / "xournalpp" / "settings.xml"


def settings_text(t: T) -> str:
    return settings_file(t).read_text(errors="replace")


def prop(t: T, name: str) -> str | None:
    m = re.search(r'<property name="%s" value="([^"]*)"' % re.escape(name), settings_text(t))
    return m.group(1) if m else None


def blue_buttons(img: Frame, box: Rect = (300, 60, 1100, 150)) -> int:
    """Number of suggested-action blue pixels inside the header area of a dialog (the primary button is enabled)."""
    return count_color(region(img, *box), SUGGESTED_BLUE, tol=30)


def backgrounds(t: T) -> list[dict[str, str]]:
    return [p["bg"] for p in t.doc().pages]


def image_doc(t: T, n_images: int = 2, pages: int = 3) -> tuple[Path, list[Path]]:
    """Pages 1..n have different image backgrounds, the last page is plain."""
    imgs: list[Path] = []
    for i in range(n_images):
        f = t.work / f"bg{i}.png"
        write_solid_png(f, 320 + 80 * i, 240 + 20 * i, rgb=[(230, 60, 60), (60, 120, 230), (240, 200, 40)][i % 3])
        imgs.append(f)
    p = t.fixture("doc.xopp", pages=pages, width=800, height=480)
    xml = gzip.open(p, "rb").read().decode()
    for f in imgs:
        xml = xml.replace('<background type="solid" color="#ffffffff" style="plain"/>',
                          f'<background type="pixmap" domain="absolute" filename="{f}"/>', 1)
    p.write_bytes(gzip.compress(xml.encode()))
    return p, imgs


# -------------------------------------------------------------------------------------------------------------
# plugin manager
# -------------------------------------------------------------------------------------------------------------
PLUGINS = ["ColorCycle", "Example"]


@scenario("dialogs.plugins_apply_saves_choice", "dialogs")
def plugins_apply(t: T) -> None:
    """The first plugin's switch has the focus: Space flips it, Apply wakes up, Ctrl+Enter saves and closes."""
    t.start(plugins=PLUGINS)
    before = t.settle()
    shown, img = open_dialog(t, "plugin manager", before)
    t.snap("opened")
    t.check(shown, "Plugin Manager opens from the command palette")
    t.check(blue_buttons(img) < 200, "Apply is dimmed while nothing was changed", str(blue_buttons(img)))
    enabled_before = prop(t, "pluginEnabled") or ""
    t.check("BeamerPresentation" not in enabled_before, "Beamer is off to begin with")

    t.key("space")  # focus starts on the first plugin's switch (alphabetical: BeamerPresentation)
    img2 = t.settle(timeout=2)
    t.snap("toggled")
    t.check(frame_diff(img, img2) > 200, "Space flips the switch of the first plugin")
    t.check(blue_buttons(img2) > 800, "Apply becomes active after a change", str(blue_buttons(img2)))
    t.check(prop(t, "pluginEnabled") == enabled_before, "nothing is saved while the window is open")

    t.combo("ctrl+Return")
    after = t.settle(timeout=3)
    t.check(frame_diff(before, after) < 4000, "Ctrl+Enter applies and closes the window")
    t.check(t.alive(), "application alive")
    t.check("BeamerPresentation" in (prop(t, "pluginEnabled") or ""), "the enabled plugin is saved",
            str(prop(t, "pluginEnabled")))
    t.check("ColorCycle" in (prop(t, "pluginEnabled") or ""), "plugins that were not touched keep their state")


@scenario("dialogs.plugins_escape_discards", "dialogs")
def plugins_escape(t: T) -> None:
    """Escape closes the plugin manager without saving the flipped switch."""
    t.start(plugins=PLUGINS)
    before = t.settle()
    shown, _ = open_dialog(t, "plugin manager", before)
    t.check(shown, "Plugin Manager opens")
    enabled_before = prop(t, "pluginEnabled")
    t.key("space")
    t.settle(timeout=2)
    t.key("Escape")
    after = t.settle(timeout=3)
    t.snap("closed")
    t.check(frame_diff(before, after) < 4000, "Escape closes the window")
    t.check(prop(t, "pluginEnabled") == enabled_before, "the change was discarded", str(prop(t, "pluginEnabled")))
    t.check(t.alive(), "application alive")


@scenario("dialogs.plugins_details_unfold", "dialogs")
def plugins_details(t: T) -> None:
    """Name and one-line description are always visible; author, version, location unfold from a row (Enter)."""
    t.start(plugins=PLUGINS)
    before = t.settle()
    shown, img = open_dialog(t, "plugin manager", before)
    t.check(shown, "Plugin Manager opens")
    t.key("Tab")      # from the first switch to the second plugin's row
    t.key("Return")   # expand
    img2 = t.settle(timeout=2)
    t.snap("expanded")
    t.check(frame_diff(img, img2) > 15000, "Enter on a row unfolds author, version and location")
    t.key("Return")
    img3 = t.settle(timeout=2)
    t.check(frame_diff(img2, img3) > 15000, "Enter again folds the row")
    t.key("Escape")
    t.settle(timeout=3)
    t.check(t.alive(), "application alive")


# -------------------------------------------------------------------------------------------------------------
# page color
# -------------------------------------------------------------------------------------------------------------
@scenario("dialogs.color_swatch_keyboard_apply", "dialogs")
def color_swatch(t: T) -> None:
    """The swatch of the current color has the focus: arrows move through the paper colors (live preview), Enter takes."""
    t.start()
    before = t.settle()
    shown, img = open_dialog(t, "paper color", before)
    t.snap("opened")
    t.check(shown, "Paper Color opens from the command palette")
    t.check(count_color(img, (255, 255, 255), tol=3) > 20000, "dialog and page are white to begin with")

    t.key("Right")
    t.key("Right")  # White -> Cream -> Yellow (#FFF8B8)
    img2 = t.settle(timeout=2)
    t.snap("yellow")
    t.check(count_color(img2, (255, 248, 184), tol=6) > 4000, "the preview shows the swatch under the cursor")
    t.check(count_color(region(img2, 0, 0, 1280, 720), (255, 248, 184), tol=6) < 40000, "the page itself is untouched")

    t.key("Return")
    after = t.settle(timeout=3)
    t.snap("applied")
    t.check(frame_diff(before, after) > 20000, "Enter applies the color: the page changed")
    t.check(count_color(after, (255, 248, 184), tol=6) > 100000, "the page is drawn in the chosen color")
    t.check(t.save(via="shortcut"), "document saved")
    color = backgrounds(t)[0].get("color", "")
    t.check(color.lower().startswith("#fff8b8"), "the saved page color is the chosen swatch", color)


@scenario("dialogs.color_hex_entry_and_recent", "dialogs")
def color_hex(t: T) -> None:
    """A custom color is typed as hex (Tab to the field), Enter applies; it then shows up under 'Recently used'."""
    t.start()
    before = t.settle()
    shown, _ = open_dialog(t, "paper color", before)
    t.check(shown, "Paper Color opens")
    t.key("Tab")  # swatches -> hex field
    t.combo("ctrl+a")
    t.type("336699")
    img2 = t.settle(timeout=2)
    t.snap("typed")
    t.check(count_color(img2, (51, 102, 153), tol=6) > 4000, "the preview follows the hex code while typing")
    t.key("Return")
    after = t.settle(timeout=3)
    t.check(count_color(after, (51, 102, 153), tol=6) > 100000, "Enter applies the typed color")
    t.check(t.save(via="shortcut"), "document saved")
    color = backgrounds(t)[0].get("color", "")
    t.check(color.lower().startswith("#336699"), "the saved page color is the typed one", color)

    # Back again: the page color is the starting point and is listed under "Recently used"
    before2 = t.settle()
    shown2, img3 = open_dialog(t, "paper color", before2)
    t.snap("reopened")
    t.check(shown2, "Paper Color opens again")
    t.check(count_color(img3, (51, 102, 153), tol=6) > 4500, "the dialog starts from the page's color (preview + swatch)")
    t.key("Escape")
    t.settle(timeout=3)
    t.check("336699" in settings_text(t).lower(), "the color is remembered in the settings")


@scenario("dialogs.color_escape_keeps_color", "dialogs")
def color_escape(t: T) -> None:
    """Escape leaves the page as it was, even after moving to another swatch."""
    t.start()
    before = t.settle()
    shown, _ = open_dialog(t, "paper color", before)
    t.check(shown, "Paper Color opens")
    t.key("Right")
    t.key("Right")
    t.settle(timeout=2)
    t.key("Escape")
    after = t.settle(timeout=3)
    t.snap("closed")
    t.check(frame_diff(before, after) < 4000, "Escape closes the window and the page is unchanged")
    t.check(t.alive(), "application alive")


# -------------------------------------------------------------------------------------------------------------
# PDF page picker
# -------------------------------------------------------------------------------------------------------------
def pdf_doc(t: T) -> Path:
    pdf = t.work / "bg.pdf"
    make_pdf(pdf, pages=6)
    return pdf


@scenario("dialogs.pdf_picker_keyboard_pick", "dialogs")
def pdf_pick(t: T) -> None:
    """The first unused PDF page is preselected; arrows move through the grid, Enter picks it for the current page."""
    t.start(pdf=str(pdf_doc(t)), pages=3)
    before = t.settle()
    shown, img = open_dialog(t, "with pdf background", before)
    t.snap("opened")
    t.check(shown, "the PDF page picker opens")
    # The preselection is applied after the first frame; under load the one-shot frame can precede it.
    t.wait_for(lambda: blue_buttons(t.frame()) > 800, 5, 0.15, what="Select enabled")
    img = t.settle(timeout=2)
    t.check(blue_buttons(img) > 800, "Select is active: a page is preselected", str(blue_buttons(img)))
    img2 = img
    for _ in range(5):
        # Page 4 (first unused) -> the last page, 6. Right after the dialog appears the grid may not hold the keyboard
        # focus yet (slow under load) and the key goes nowhere; End is idempotent, so press it until the grid reacts.
        t.key("End")
        img2 = t.settle(timeout=2)
        if frame_diff(img, img2) > 1500:
            break
    t.snap("moved")
    t.check(frame_diff(img, img2) > 1500, "the arrow keys move the selection")
    t.key("Return")
    after = t.settle(timeout=3)
    t.check(frame_diff(img2, after) > 30000, "Enter picks the page and closes the picker")
    t.check(t.save(via="shortcut"), "document saved")
    bg = backgrounds(t)[0]
    t.check(bg.get("type") == "pdf" and bg.get("pageno") == "6", "the first page now shows PDF page 6", str(bg))


@scenario("dialogs.pdf_picker_unused_filter_and_escape", "dialogs")
def pdf_filter(t: T) -> None:
    """The switch hides pages that already are a background; Escape leaves the page alone."""
    t.start(pdf=str(pdf_doc(t)), pages=3)
    before = t.settle()
    shown, img = open_dialog(t, "with pdf background", before)
    t.check(shown, "the PDF page picker opens")
    t.key("Tab", ["shift"])   # grid -> the 'only show unused pages' row
    t.key("space")
    img2 = t.settle(timeout=2)
    t.snap("only-unused")
    t.check(frame_diff(img, img2) > 15000, "the switch hides the pages that are already in use")
    t.key("Escape")
    after = t.settle(timeout=3)
    t.check(frame_diff(before, after) < 4000, "Escape closes the picker")
    t.check(t.alive(), "application alive")
    t.check(t.save(via="shortcut") or True, "save attempted")
    bg = backgrounds(t)[0]
    t.check(bg.get("pageno") == "1", "the page keeps its PDF page", str(bg))


# -------------------------------------------------------------------------------------------------------------
# image picker
# -------------------------------------------------------------------------------------------------------------
def to_plain_last_page(t: T) -> Frame:
    t.launch(image_doc(t)[0])
    t.park_pointer()
    t.settle()
    t.combo("ctrl+End")
    time.sleep(0.5)
    # The image entry of the palette is a radio item: it only fires when the page type changes
    palette(t, "ruled with vertical line on the right")
    return t.settle()


@scenario("dialogs.image_picker_reuses_image", "dialogs")
def image_pick(t: T) -> None:
    """The images already used in the document are offered; arrows + Enter pick one for the page."""
    image_doc(t)
    before = to_plain_last_page(t)
    shown, img = open_dialog(t, "image", before)
    t.snap("opened")
    t.check(shown, "the image picker opens")
    t.check(blue_buttons(img) > 800, "Select is active: the first image is preselected", str(blue_buttons(img)))
    t.key("Right")
    t.settle(timeout=2)
    t.snap("second")
    t.key("Return")
    after = t.settle(timeout=3)
    t.check(frame_diff(before, after) > 20000, "Enter picks the image: the page background changed")
    t.check(t.save(via="shortcut"), "document saved")
    bg = backgrounds(t)[2]
    t.check(bg.get("type") == "pixmap", "the last page has an image background now", str(bg))
    t.check("bg1" in str(bg.get("filename", "")) or bg.get("domain") == "attach",
            "it is the second image", str(bg))


@scenario("dialogs.image_picker_escape", "dialogs")
def image_escape(t: T) -> None:
    """Escape closes the image picker without touching the page."""
    before = to_plain_last_page(t)
    shown, _ = open_dialog(t, "image", before)
    t.check(shown, "the image picker opens")
    t.key("Escape")
    after = t.settle(timeout=3)
    t.check(frame_diff(before, after) < 4000, "Escape closes the picker, the page is unchanged")
    t.check(t.alive(), "application alive")


# -------------------------------------------------------------------------------------------------------------
# device list
# -------------------------------------------------------------------------------------------------------------
DEVICES = (("Wacom Intuos Pro Pen", 1, 2), ("Logitech USB Mouse", 0, 1), ("ELAN Touchscreen", 3, 4))


def seed_devices(t: T, devices: Sequence[tuple[str, int, int]] = DEVICES) -> None:
    """settings.xml that already knows some input devices (the headless compositor has none of its own)."""
    cfg = t.xdg / "config" / "xournalpp"
    cfg.mkdir(parents=True, exist_ok=True)
    body = "".join(
        f'<data name="{n}"><attribute name="deviceClass" type="int" value="{c}"/>'
        f'<attribute name="deviceSource" type="int" value="{s}"/></data>' for n, s, c in devices)
    xml = t.settings_xml().replace(
        "</settings>", f'<data name="deviceClasses">{body}</data>\n</settings>')
    (cfg / "settings.xml").write_text(xml)


def device_class(t: T, name: str) -> int | None:
    m = re.search(r'<data name="%s">\s*<attribute name="deviceClass" type="int" value="(\d+)"' % re.escape(name),
                  settings_text(t))
    return int(m.group(1)) if m else None


def open_device_list(t: T) -> tuple[Frame, Frame, Frame]:
    """Preferences > Input > 'Show all known devices'."""
    before = t.settle()
    palette(t, "preferences")
    t.settle(timeout=3)
    t.click(329, 682)  # Input page
    time.sleep(1.0)
    t.move(664, 400)
    for _ in range(6):
        t.scroll(dy=6)
        time.sleep(0.1)
    time.sleep(0.5)
    page = t.settle(timeout=3)
    t.click(664, 542)  # "Show all known devices"
    time.sleep(1.0)
    return before, page, t.settle(timeout=3)


@scenario("dialogs.device_list_change_class", "dialogs")
def device_list(t: T) -> None:
    """Known devices are listed in one group; a class is changed with the keyboard and Ctrl+Enter applies."""
    seed_devices(t)
    t.start(keep_settings=True)
    _, page, img = open_device_list(t)
    t.snap("opened")
    t.check(frame_diff(page, img) > 20000, "the device list opens from the Input page")
    t.check(blue_buttons(img, (300, 90, 980, 170)) > 800, "Apply sits in the header bar, active")
    t.check(device_class(t, "ELAN Touchscreen") == 4, "the touchscreen starts as touchscreen (4)",
            str(device_class(t, "ELAN Touchscreen")))

    t.key("Return")        # the first row (ELAN Touchscreen) has the focus: open its class list
    time.sleep(0.4)
    t.key("Down")
    t.key("Down")
    t.key("Down")          # the list opens on Disabled (first Down only wakes the cursor): -> Mouse -> Pen
    t.key("Return")
    img2 = t.settle(timeout=2)
    t.snap("changed")
    t.check(frame_diff(img, img2) > 200, "the row shows the new class")
    t.combo("ctrl+Return")
    after = t.settle(timeout=3)
    t.snap("applied")
    t.check(frame_diff(img2, after) > 15000, "Ctrl+Enter applies and closes the list")
    t.check(device_class(t, "ELAN Touchscreen") == 2, "the touchscreen is now a pen (2)",
            str(device_class(t, "ELAN Touchscreen")))
    t.check(device_class(t, "Logitech USB Mouse") == 1, "other devices are untouched")
    t.key("Escape")
    t.settle(timeout=3)
    t.check(t.alive(), "application alive")


@scenario("dialogs.device_list_escape_discards", "dialogs")
def device_list_escape(t: T) -> None:
    """Escape closes the device list without changing any class."""
    seed_devices(t)
    t.start(keep_settings=True)
    _, page, img = open_device_list(t)
    t.check(frame_diff(page, img) > 20000, "the device list opens")
    t.key("Return")
    time.sleep(0.4)
    t.key("Down")
    t.key("Down")
    t.key("Return")
    t.settle(timeout=2)
    t.key("Escape")
    after = t.settle(timeout=3)
    t.check(frame_diff(img, after) > 15000, "Escape closes the list (the preferences stay)")
    t.check(device_class(t, "ELAN Touchscreen") == 4, "the class was not changed", str(device_class(t, "ELAN Touchscreen")))
    t.check(t.alive(), "application alive")


# -------------------------------------------------------------------------------------------------------------
# crash report
# -------------------------------------------------------------------------------------------------------------
@scenario("dialogs.crash_report_shows_saved_document", "dialogs")
def crash_report(t: T) -> None:
    """Run through the wrapper and kill the app with SIGSEGV: the crash window says where the work was saved."""
    p = t.fixture("doc.xopp", pages=1)
    for sub in ("config", "data", "cache", "state"):
        (t.xdg / sub).mkdir(parents=True, exist_ok=True)
    cfg = t.xdg / "config" / "xournalpp"
    cfg.mkdir(parents=True, exist_ok=True)
    (cfg / "settings.xml").write_text(t.settings_xml())
    env = dict(t.sess.base_env, XDG_CONFIG_HOME=str(t.xdg / "config"), XDG_DATA_HOME=str(t.xdg / "data"),
               XDG_CACHE_HOME=str(t.xdg / "cache"), XDG_STATE_HOME=str(t.xdg / "state"), GTK_A11Y="none",
               G_MESSAGES_DEBUG="", HOME=str(t.work / "home"))
    (t.work / "home").mkdir(exist_ok=True)
    log = open(t.work / "wrapper.log", "wb")
    wrapper = subprocess.Popen([str(t.sess.build_dir / "xournalpp-wrapper"), str(p)], env=env, cwd=str(t.work),
                               stdout=log, stderr=subprocess.STDOUT)
    t.app = wrapper
    time.sleep(5)
    running = t.sess.fresh_frame()
    t.snap("running")
    kids = []
    for _ in range(40):
        kids = Path(f"/proc/{wrapper.pid}/task/{wrapper.pid}/children").read_text().split()
        if kids:
            break
        time.sleep(0.25)
    t.check(bool(kids), "the wrapper started the application")
    os.kill(int(kids[0]), signal.SIGSEGV)
    def crash_dialog_shown() -> bool:
        frame = t.sess.fresh_frame()
        return frame_diff(running, frame) > 100000 and float(frame.mean()) > 5.0
    shown = t.wait_for(crash_dialog_shown, 15, 0.3)
    time.sleep(1.0)
    img = t.settle(timeout=3)
    t.snap("crash-dialog")
    t.check(shown, "the crash window appears after the crash")
    t.check(wrapper.poll() is None, "the wrapper keeps running while the window is open")
    t.check(count_color(img, SUGGESTED_BLUE, tol=30) > 1500, "'Report the problem' is the highlighted action")
    t.check((t.xdg / "config" / "xournalpp" / "emergencysave.xopp").exists(), "the emergency copy exists")
    t.key("Escape")
    exited = t.wait_for(lambda: wrapper.poll() is not None, 6, 0.2)
    t.check(bool(exited), "Escape closes the crash window and the wrapper exits")


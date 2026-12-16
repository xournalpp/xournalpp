"""Preferences window (AdwPreferencesWindow, Ctrl+K "Preferences").

Settings are applied when the window is closed (Escape / close button) and only if something was changed. The page
bar at the bottom of the window switches between the pages; Ctrl+F opens the built-in search.
"""
import os
import re
import shutil
import time
from pathlib import Path

from e2elib import (Frame, T, frame_diff, region, scenario)

PAGE_NAMES = ["files", "input", "mouse", "stylus", "touch", "view", "zoom", "drawing", "tools", "audio", "latex",
              "language", "palette"]
# Page bar of the 900px wide window at 1280x720: one 67px tab per page, from x=262
PAGE_BAR_Y = 682


def page_x(name: str) -> int:
    return 262 + int(PAGE_NAMES.index(name) * 67.2)


def settings_file(t: T) -> Path:
    return t.xdg / "config" / "xournalpp" / "settings.xml"


def prop(t: T, name: str) -> str | None:
    """Value of <property name="..." value="..."/> in the saved settings.xml (None if absent)."""
    m = re.search(r'<property name="%s" value="([^"]*)"' % re.escape(name), settings_file(t).read_text(errors="replace"))
    return m.group(1) if m else None


def open_prefs(t: T) -> tuple[Frame, bool, Frame]:
    """Open the window through the command palette (Ctrl+K) and wait until it is up."""
    before = t.settle()
    t.open_palette()
    t.type("preferences")
    t.settle(timeout=2, quiet=0.25)
    t.key("Return")
    shown = t.wait_for(lambda: frame_diff(before, t.frame()) > 30000, 6, 0.15)
    time.sleep(0.8)
    return before, bool(shown), t.settle(timeout=3)


def close_prefs(t: T, before: Frame) -> Frame:
    t.key("Escape")
    t.wait_for(lambda: frame_diff(before, t.frame()) < 4000, 4, 0.2)
    return t.settle(timeout=3)


def goto(t: T, name: str) -> Frame:
    t.click(page_x(name), PAGE_BAR_Y)
    time.sleep(0.9)
    return t.settle(timeout=2, quiet=0.3)


# -------------------------------------------------------------------------------------------------------------
@scenario("dialogs.prefs_keyboard_edit_applies_on_close", "dialogs")
def prefs_keyboard_edit(t: T) -> None:
    """A switch and a spin value are changed with the keyboard only; Escape closes the window and applies them."""
    t.start()
    before, shown, img = open_prefs(t)
    t.snap("opened")
    t.check(shown, "Preferences opens from the command palette")
    t.check(prop(t, "autosaveEnabled") == "false", "autosave is off to begin with", str(prop(t, "autosaveEnabled")))

    # The first setting of the first page has the keyboard focus: Enter flips the Autosave switch
    t.key("Return")
    after_switch = t.settle(timeout=2)
    t.check(frame_diff(img, after_switch) > 300, "Enter on the focused Autosave row flips the switch")
    # Tab goes to the (now enabled) interval, Up raises it by two minutes
    t.key("Tab")
    t.key("Up")
    t.key("Up")
    img2 = t.settle(timeout=2)
    t.snap("edited")
    t.check(frame_diff(after_switch, img2) > 100, "the interval changes with the Up key")
    t.check(prop(t, "autosaveEnabled") == "false", "nothing is written while the window is open")

    after = close_prefs(t, before)
    t.snap("closed")
    t.check(frame_diff(before, after) < 4000, "Escape closes the window")
    t.check(t.alive(), "application alive after closing")
    t.check(prop(t, "autosaveEnabled") == "true", "autosave switch saved", str(prop(t, "autosaveEnabled")))
    t.check(prop(t, "autosaveTimeout") == "5", "autosave interval saved (3 + 2)", str(prop(t, "autosaveTimeout")))


@scenario("dialogs.prefs_escape_without_changes", "dialogs")
def prefs_escape_untouched(t: T) -> None:
    """Closing Preferences without touching anything leaves the settings file alone."""
    t.start()
    mt = settings_file(t).stat().st_mtime_ns
    before, shown, _ = open_prefs(t)
    t.check(shown, "Preferences opens")
    for name in ("view", "zoom", "stylus"):
        goto(t, name)       # looking around is not changing
    close_prefs(t, before)
    t.check(t.alive(), "application alive after closing")
    t.check(settings_file(t).stat().st_mtime_ns == mt, "settings.xml is not rewritten when nothing changed")


@scenario("dialogs.prefs_search_finds_setting", "dialogs")
def prefs_search(t: T) -> None:
    """Ctrl+F searches all pages; picking a result jumps to the setting, which is then toggled with Enter."""
    t.start()
    before, shown, img = open_prefs(t)
    t.check(shown, "Preferences opens")
    t.check(prop(t, "pressureSensitivity") in (None, "true"), "pressure sensitivity starts enabled",
            str(prop(t, "pressureSensitivity")))
    start_value = prop(t, "pressureGuessing")
    t.combo("ctrl+f")
    time.sleep(0.5)
    t.type("pressure inf")
    results = t.settle(timeout=3, quiet=0.4)
    t.snap("search-results")
    t.check(frame_diff(img, results) > 20000, "search shows a result list instead of the Files page")
    # the result list holds a single entry: Enter moves from the search field into the list, Enter picks the row
    t.key("Return")
    time.sleep(0.4)
    t.key("Return")
    time.sleep(1.0)
    page = t.settle(timeout=3)
    t.snap("search-jump")
    t.check(frame_diff(results, page) > 20000, "picking the result jumps to the setting's page")
    t.key("Return")
    t.settle(timeout=2)
    t.snap("search-toggled")
    close_prefs(t, before)
    t.check(prop(t, "pressureGuessing") != start_value,
            "pressure inference found by search was toggled and saved", f"{start_value} -> {prop(t, 'pressureGuessing')}")


@scenario("dialogs.prefs_palette_page_lists_palettes", "dialogs")
def prefs_palette(t: T) -> None:
    """The Palette page lists the palettes; a different one is chosen with the keyboard and saved."""
    t.start()
    pal_dir = t.xdg / "config" / "xournalpp" / "palettes"
    pal_dir.mkdir(parents=True, exist_ok=True)
    src = Path(__file__).resolve().parents[2] / "palettes"
    for f in sorted(src.glob("*.gpl")):
        shutil.copy(f, pal_dir / f.name)
    before, shown, _ = open_prefs(t)
    t.check(shown, "Preferences opens")
    goto(t, "palette")
    t.snap("palette-page")
    rows = region(t.frame(), 377, 200, 952, 400)
    t.check(int((rows.sum(axis=2) < 600).sum()) > 400, "palette names and swatches are drawn on the page")
    t.key("Tab")      # into the list
    t.key("Down")
    t.key("Return")
    t.settle(timeout=2)
    t.snap("palette-chosen")
    close_prefs(t, before)
    chosen = prop(t, "colorPalette")
    t.check(chosen is not None and chosen.endswith(".gpl"), "the chosen palette is saved", str(chosen))


# -------------------------------------------------------------------------------------------------------------
@scenario("dialogs.prefs_pages_render", "dialogs")
def prefs_pages(t: T) -> None:
    """Every page opens and draws its settings (screenshots of each page for the gallery)."""
    t.start()
    before, shown, _ = open_prefs(t)
    t.check(shown, "Preferences opens")
    for name in PAGE_NAMES:
        page = goto(t, name)
        t.snap(name)
        body = region(page, 380, 120, 950, 650)
        t.check(int((body.sum(axis=2) < 600).sum()) > 300, f"page '{name}' draws its content")
    close_prefs(t, before)
    t.check(t.alive(), "application alive after visiting all pages")


# Exploratory helper (not part of the regular suite: needs PREFS_EXPLORE=1): scrolls through chosen pages
if os.environ.get("PREFS_EXPLORE"):
    @scenario("dialogs.prefs_explore", "dialogs")
    def prefs_explore(t: T) -> None:
        t.start()
        open_prefs(t)
        only = os.environ.get("PREFS_PAGES", "").split(",")
        for name in PAGE_NAMES:
            if only != [""] and name not in only:
                continue
            goto(t, name)
            t.move(664, 400)
            for n in range(14):
                prev = t.frame()
                t.snap(f"{name}-{n}")
                for _ in range(3):
                    t.scroll(dy=3)
                    time.sleep(0.05)
                time.sleep(0.4)
                if frame_diff(prev, t.settle(timeout=2, quiet=0.3)) < 200:
                    break
        t.check(True, "explored")

---
name: Xournal++ (keyboard-first fork)
description: A notebook and PDF annotator in stock Adwaita, where the canvas owns the window and the chrome reports state.
colors:
  accent: "#3584e4"
  accent-text: "#0461be"
  window-bg: "#fafafb"
  view-bg: "#ffffff"
  window-fg: "rgb(0 0 6 / 80%)"
typography:
  title:
    fontFamily: "system-ui"
    fontSize: "1em"
    fontWeight: 700
  heading:
    fontFamily: "system-ui"
    fontSize: "1em"
    fontWeight: 700
  body:
    fontFamily: "system-ui"
    fontSize: "1em"
    fontWeight: 400
  caption:
    fontFamily: "system-ui"
    fontSize: "0.82em"
    fontWeight: 400
    fontFeature: "\"tnum\" 1"
  keycap:
    fontFamily: "system-ui"
    fontSize: "0.85em"
    fontWeight: 400
    fontFeature: "\"tnum\""
rounded:
  keycap: "5px"
  popover: "12px"
spacing:
  xxs: "3px"
  xs: "4px"
  sm: "6px"
  md: "8px"
  lg: "12px"
  xl: "18px"
components:
  keycap:
    typography: "{typography.keycap}"
    rounded: "{rounded.keycap}"
    padding: "1px 6px"
  tool-button-checked:
    textColor: "{colors.accent-text}"
  status-line:
    typography: "{typography.caption}"
    height: "28px"
    padding: "0 6px 0 10px"
  status-line-button:
    typography: "{typography.caption}"
    height: "24px"
    padding: "0 6px"
  command-palette:
    rounded: "{rounded.popover}"
    width: "520px"
  shortcut-sheet:
    rounded: "{rounded.popover}"
    width: "860px"
---

# Design System: Xournal++ (keyboard-first fork)

## Overview

**Creative North Star: "The Quiet Instrument Panel"**

The window is a page with a thin instrument panel around it. Everything above and below the canvas is stock Adwaita: an `AdwHeaderBar` with the document title, one slim strip of symbolic tool icons with no labels, and a 28px status line in dim caption text. The chrome reports state (which tool, which ink, which size, which page, which layer, what zoom); it does not display an inventory of options. Every action is reachable by name through the command palette (Ctrl+K) or by a single bare key, and the two popovers that teach and run those keys (command palette, shortcut sheet) share one visual device: the key cap.

The system defers to the platform. It carries no custom palette, no custom font, no custom shadows. The system font, the system accent, and Adwaita's light and dark styles are the whole identity; the fork adds only three small rules on top (key caps, the accent-tinted checked state, tabular numbers in the status line). The user's own environment (dark, JetBrains Mono 10, tiling compositor with server-side decorations) therefore flows straight through, and the chrome must look right in it without special casing.

Density is high and quiet. Tool icons ship in the color set by default (the owner's choice; the monochrome Lucide set is one switch away in Preferences). Beyond the icons, color in the chrome comes only from the ink swatches, which are document content, and from the accent on whatever is checked.

**Key Characteristics:**
- Stock Adwaita surfaces, system font; color tool icons by default, symbolic icons for window controls.
- The accent appears only as the checked state of a tool, size or swatch.
- Status line in dim caption text with tabular numerals.
- Key caps are the shared signature of the palette and the shortcut sheet.
- No labels in the tool strip; names live in tooltips, the palette and the sheet.

## Colors

The chrome has no palette of its own: it is Adwaita's named colors plus one accent, resolved at runtime from the system. The hex values above are Adwaita's light defaults, recorded for reference; the build always references the named colors (`@accent_bg_color`, `@accent_color`, `--window-bg-color`, `--window-fg-color`), so dark mode and a user-chosen accent apply automatically.

### Primary
- **System Accent** (accent): the checked tool, checked size and checked swatch get an accent wash at 22% alpha behind the glyph. Nowhere else in the main chrome.
- **Accent Text** (accent-text): the glyph color of a checked tool button, Adwaita's legible accent foreground.

### Neutral
- **Window Surface** (window-bg): header bar, tool strip and status line, all one continuous flat surface.
- **View White** (view-bg): popover bodies (command palette, shortcut sheet, layer popover).
- **Window Ink** (window-fg): all chrome text and symbolic icons. Secondary text is the same ink through Adwaita's `dim-label` (status line dimmed further to 75% opacity in the build).

### Named Rules
**The One Signal Rule.** The accent marks what is checked, and only that. The palette's highlighted row uses Adwaita's neutral selection, not the accent.

**The Ink Is Content Rule.** The ten swatches in the tool strip are the user's palette (document ink, loaded from the palette file), never chrome tokens. Do not derive UI colors from them.

## Typography

**Body Font:** the system UI font (Adwaita Sans/Cantarell by default; the owner runs JetBrains Mono 10).

**Character:** one family at three weights of emphasis (bold title, regular body, small dim caption). Hierarchy comes from Adwaita's style classes (`title`, `heading`, `caption`, `dim-label`), never from hard-coded sizes.

### Hierarchy
- **Title** (700, 1em): the document name in the header bar's window title; a bullet marks unsaved changes. Its subtitle is the containing folder in dim caption.
- **Heading** (700, 1em): group titles in the shortcut sheet (Tools, Color & size, Window, File...).
- **Body** (400, 1em): command labels in the palette, shortcut descriptions (wrapped at 28 characters), layer popover rows. Layer popover rows force normal weight because Adwaita bolds button labels and these read as menu rows.
- **Caption** (400, 0.82em, tabular numerals): every status-line label and button, and the menu path beside each palette command. Dim except for the current tool name.
- **Key cap** (400, 0.85em, tabular numerals): key names inside key caps.

### Named Rules
**The Tabular Status Rule.** Every number in the status line (page, zoom) uses tabular figures so the line never jitters as values change.

## Layout

Vertical stack inside an `AdwToolbarView`: one header bar that holds the tool strip permanently (the shipped Keyboard layout: select | pen, highlighter, eraser, laser, text, LaTeX, image | shape and fill | size), the canvas with the color palette floating over its left edge, then the status line. There is no menubar and no second toolbar row: the primary menu and the command palette carry everything else. The canvas takes every remaining pixel.

- **Header bar:** undo and redo at the start; the tool strip in the center (the document name lives in the status line); at the end, from the outer edge inward, the primary menu (☰, Ctrl+Shift+M), the sidebar toggle (Ctrl+\), and the command palette button (Ctrl+K). The primary menu sits at the end, per the GNOME HIG.
- **Tool strip:** one row of flat icon buttons (3px padding), grouped by separators, horizontally scrollable when the window is narrow rather than wrapping or truncating.
- **Status line:** 28px tall, 8px between items, 10px start and 6px end insets. Left: tool name, a 10px ink dot, size name, and a context hint that fills and ellipsizes. Right: page, layer and zoom, each a flat 24px button that acts (go to page, choose layer, fit page).
- **Popovers:** command palette 520px wide (6px insets around the search entry and rows, 12px between row parts, 3px vertical row padding); shortcut sheet 860px wide in a flow of up to three columns, 12px insets, groups separated by 18px, row grid 12px by 6px, scrolling past 540px.

Spacing steps actually used: 3, 4, 6, 8, 12, 18px.

## Elevation & Depth

Flat. The header bar, tool strip and status line form one flat surface with no added shadows; the only depth in the main chrome is Adwaita's own popover elevation. The single custom depth cue is the key cap's 1px inset bottom edge, which makes it read as a physical key.

**The Borrowed Depth Rule.** Do not add shadows to main-window chrome. Popovers get their elevation from Adwaita.

## Shapes

Adwaita's corner language throughout: rounded popovers (12px), Adwaita's rounded button and row highlights. Key caps are small rounded rectangles (5px). The ink dot in the status line is a circle with a faint 1px outline (window ink at 25%) so pale inks stay visible on any surface.

## Components

### Key Cap (signature)
- **Character:** a quiet physical key; one cap per key, so Ctrl+Shift+S is three caps 4px apart.
- **Shape:** 5px radius, 1px by 6px padding, at least 1.4em wide.
- **Color:** current text color at 8% alpha as fill, with a 1px inset bottom edge at 18% alpha. Works unchanged in light and dark.
- **Where:** right edge of each command-palette row; left column of each shortcut-sheet row.

### Tool Strip Buttons
- **Rest:** flat, transparent, no border, 3px padding, symbolic monochrome icon.
- **Checked:** accent fill at 22% alpha, glyph in accent text color. Applies identically to tools, sizes, swatches and the fill toggle.
- **Dropdown siblings:** a small chevron button after a tool opens its variants (pen styles, eraser modes, shapes).

### Command Palette
- **Structure:** search entry ("Type a command"), then a navigation-sidebar list. Each row: a checkmark slot (shown only for active toggles), command label, dim caption menu path that expands, key caps.
- **States:** Adwaita neutral row selection; an empty query lists recent commands first; "No matching command" in dim text with 18px above and below.

### Shortcut Sheet
- **Structure:** search entry ("Search shortcuts"), then heading groups in a flow box (up to three columns), each a two-column grid of key caps and wrapped descriptions. Always includes the bare-key table.

### Status Line
- **Structure:** caption-size, dim, tabular text; the tool name alone stays at full ink. Page, layer and zoom are flat buttons that stay legible when disabled (no disabled fade on the page count).
- **Hint:** one context line that changes with state: "Ctrl+K commands · ? shortcuts" by default, then editing, selection, hand and text hints.

### Layer Popover
- **Rows:** flat, frameless buttons with left-aligned normal-weight labels ("Show All Layers", "New Layer Above"...), grouped by separators, above the layer list of radio and visibility check rows.

## Do's and Don'ts

### Do:
- **Do** reference Adwaita named colors (`@accent_bg_color`, `@accent_color`, `--window-fg-color`) instead of hex values, so dark mode and the user's accent apply.
- **Do** use Adwaita style classes (`caption`, `dim-label`, `heading`, `flat`, `navigation-sidebar`) for hierarchy and state before writing CSS.
- **Do** show a shortcut as key caps wherever it is listed (palette rows, shortcut sheet).
- **Do** use tabular figures for any changing number in the chrome.
- **Do** give every new action a name in the command palette, and put its accelerator in its tooltip ("Undo (Ctrl+Z)").

### Don't:
- **Don't** use the accent for anything but the checked state (no accent text, links, badges or headers in the main chrome).
- **Don't** add text labels to the tool strip; names belong in tooltips, the palette and the sheet.
- **Don't** add a second always-visible toolbar row or put controls in the status line beyond page, layer and zoom.
- **Don't** add shadows or custom surfaces to the header bar, tool strip or status line.
- **Don't** mix icon sets: one tool icon set at a time (color by default, Lucide monochrome optional); window controls stay symbolic.

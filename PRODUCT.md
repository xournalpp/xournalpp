# Product

<!-- impeccable:product-schema 1 -->

## Platform

desktop

Native Linux desktop app: GTK 4.10+ with Libadwaita 1.4+. Not web. GNOME HIG and Adwaita are the native conventions.

## Users

The primary user is one person, the fork's owner, mostly using **keyboard + mouse**. They annotate PDFs, type text and LaTeX, sketch shapes, and take structured notes. Hands stay on the keyboard. The mouse or touchpad places things on the page. A stylus is supported but secondary.

## Product Purpose

Xournal++ is a handwriting and annotation notebook for `.xopp` journals and PDFs. This fork exists to make it a fast, keyboard-first GTK4/Libadwaita app that keeps all upstream capabilities plus the fork's additions.

## Positioning

It is a notebook and PDF annotator you can drive almost entirely from the keyboard. Every action is reachable by name (command palette) or by a single key, while the canvas keeps full pen, shape and PDF tooling.

## Operating Context

- Runs under a tiling Wayland compositor (niri) at scale 2 with "prefer no client-side decorations" set. The window must respect SSD/no-CSD.
- The system is dark (`prefer-dark`), and the system font is JetBrains Mono 10.
- Sessions are long, focused work on one document. Typical actions:
  - switch tools and colors;
  - add, delete and navigate pages;
  - export to PDF.

## Capabilities and Constraints

- Every upstream feature stays reachable, plus the fork extras:
  - smart select;
  - laser pointer;
  - circle tool;
  - Shift-axis selection behaviour;
  - HiDPI tile-cached canvas;
  - the plugins.
- A `toolbar.ini` layout has two slots, `toolbarTop1` (header tool strip) and `toolbarLeft1` (floating palette); other `toolbar*` slots of older layouts are ignored. The shipped layouts are Keyboard (default), Keyboard (more tools) and Minimal.
- The classic chrome (menubar and multi-slot toolbars) is removed by decision of 2026-12-13: one keyboard-first window layout.
- The drag-and-drop toolbar customization UI is dropped by decision of 2026-12-10.
- Bare-key tool shortcuts are approved. They are active only when not typing text.
- The E2E harness (`scripts/e2e/run-e2e.sh`) must keep passing; scenarios may be updated where the UI deliberately changed.

## Product Principles

1. Keyboard first, mouse welcome. Every action has a name, most have a key, and none require hunting through icons.
2. Show state, not inventory. Chrome tells you what is active (tool, color, size, page), not every option available.
3. Native over novel. Use Adwaita and GNOME conventions (header bar, primary menu, toasts, Ctrl+?; no function keys).
4. Simplify without amputating. Rarely used features move behind the palette and menu, and nothing is deleted from the product.

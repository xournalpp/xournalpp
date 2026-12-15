/*
 * Xournal++
 *
 * Ignores touches on the scrollbars of a GtkScrolledWindow while its content is in use
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <functional>

#include <gtk/gtk.h>

namespace xoj::gui {

/**
 * Make the scrollbars of a scrolled window ignore a touch that begins while the content is already being touched, or
 * while isContentInUse() returns true. A touch on the content only counts while its last event is less than a second
 * old, in case its end went elsewhere. The scrollbars work as usual otherwise.
 *
 * - GTK 3 crashes when a scrollbar is touched shortly after the content: the scrollbar takes a grab, which cancels the
 *   scrolled window's long-press gesture, and its "cancelled" handler dereferences a null event.
 *   See https://gitlab.gnome.org/GNOME/gtk/-/issues/7517
 * - The palm would otherwise scroll the document in the middle of a pen stroke.
 *
 * @param isContentInUse (optional) additional condition, for input other than touch
 */
void ignoreScrollbarTouchWhileInUse(GtkScrolledWindow* scrolledWindow, std::function<bool()> isContentInUse = {});

};  // namespace xoj::gui

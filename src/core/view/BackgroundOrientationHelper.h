/*
 * Xournal++
 *
 * Helper function(s) for page orientation
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cairo.h>  // for cairo_t

#include "model/PageRef.h"  // for ConstPageRef
#include "model/XojPage.h"  // for BackgroundOrientation

namespace xoj::view {
void cairoRotatePage(cairo_t* cr, ConstPageRef page);
void cairoRotatePage(cairo_t* cr, BackgroundOrientation bgOrient, double pageWidth, double pageHeight);
}  // namespace xoj::view

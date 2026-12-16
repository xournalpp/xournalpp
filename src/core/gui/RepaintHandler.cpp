#include "RepaintHandler.h"

#include "gui/Shadow.h"                 // for Shadow
#include "gui/widgets/XournalWidget.h"  // for gtk_xournal_repaint_area

#include "PageView.h"     // for XojPageView
#include "XournalView.h"  // for XournalView

RepaintHandler::RepaintHandler(XournalView* xournal): xournal(xournal) {}

RepaintHandler::~RepaintHandler() { this->xournal = nullptr; }

void RepaintHandler::repaintPage(const XojPageView* view) {
    auto p = view->getPixelPosition();
    int x2 = p.x + view->getDisplayWidth();
    int y2 = p.y + view->getDisplayHeight();
    gtk_xournal_repaint_area(this->xournal->getWidget(), p.x, p.y, x2, y2);
}

void RepaintHandler::repaintPageArea(const XojPageView* view, int x1, int y1, int x2, int y2) {
    auto p = view->getPixelPosition();
    gtk_xournal_repaint_area(this->xournal->getWidget(), p.x + x1, p.y + y1, p.x + x2, p.y + y2);
}

void RepaintHandler::repaintPageBorder(const XojPageView* view) {
    if (!view) {
        return;
    }
    const auto p = view->getPixelPosition();
    const int w = view->getDisplayWidth();
    const int h = view->getDisplayHeight();
    const int padTL = 2 + Shadow::getShadowTopLeftSize();
    const int padBR = 2 + Shadow::getShadowBottomRightSize();
    GtkWidget* widget = this->xournal->getWidget();
    gtk_xournal_repaint_area(widget, p.x - padTL, p.y - padTL, p.x + w + padBR, p.y);
    gtk_xournal_repaint_area(widget, p.x - padTL, p.y + h, p.x + w + padBR, p.y + h + padBR);
    gtk_xournal_repaint_area(widget, p.x - padTL, p.y, p.x, p.y + h);
    gtk_xournal_repaint_area(widget, p.x + w, p.y, p.x + w + padBR, p.y + h);
}

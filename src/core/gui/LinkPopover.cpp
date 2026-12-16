#include "LinkPopover.h"

#include <gdk/gdk.h>  // for GdkRectangle, Gdk...

#include "gui/PageView.h"               // for PageView
#include "gui/XournalView.h"            // for XournalView
#include "gui/scroll/ScrollHandling.h"  // for getPosition
#include "util/StringUtils.h"           // for markup_escape
#include "util/XojMsgBox.h"             // for XojMsgBox
#include "util/i18n.h"                  // for _, FS
#include "util/safe_casts.h"            // for round_cast

LinkPopover::LinkPopover(XournalView* view, bool markup):
        view(view), markup(markup), popover(GTK_POPOVER(gtk_popover_new()), xoj::util::adopt) {
    gtk_widget_set_parent(GTK_WIDGET(this->popover.get()), view->getWidget());
    gtk_popover_set_autohide(this->popover.get(), false);
    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    this->label = GTK_LABEL(gtk_label_new(""));

    gtk_box_append(GTK_BOX(vbox), GTK_WIDGET(this->label));
    gtk_box_set_spacing(GTK_BOX(vbox), POPOVER_PADDING);
    gtk_widget_set_hexpand(GTK_WIDGET(this->label), true);
    gtk_widget_set_vexpand(GTK_WIDGET(this->label), true);
    gtk_popover_set_child(this->popover.get(), vbox);
    g_signal_connect(this->label, "activate-link", G_CALLBACK(+[](GtkLabel* lbl, gchar* uri, gpointer) {
                         GtkRoot* root = gtk_widget_get_root(GTK_WIDGET(lbl));
                         XojMsgBox::openURL(GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, uri);
                         return true;  // default handler does not work on Windows
                     }),
                     nullptr);
}

LinkPopover::~LinkPopover() {
    if (this->popover && gtk_widget_get_parent(GTK_WIDGET(this->popover.get())) != nullptr) {
        gtk_widget_unparent(GTK_WIDGET(this->popover.get()));
    }
}

void LinkPopover::show() { gtk_widget_set_visible(GTK_WIDGET(this->popover.get()), true); }

void LinkPopover::hide() { gtk_widget_set_visible(GTK_WIDGET(this->popover.get()), false); }

void LinkPopover::popup() { gtk_popover_popup(this->popover.get()); }

void LinkPopover::popdown() { gtk_popover_popdown(this->popover.get()); }

bool LinkPopover::hasLink() const { return (this->link != nullptr); }

std::optional<xoj::util::Rectangle<double>> LinkPopover::getRect() { return rect; }

void LinkPopover::updateRect() {
    if (!this->link) {
        this->rect = std::nullopt;
        return;
    }
    this->rect = this->link->getBoundingBox();
}

void LinkPopover::updateLabel() {
    if (!this->link) {
        return;
    }
    if (this->markup) {
        std::string url = StringUtils::markup_escape(this->link->getUrl());
        std::string explanation = StringUtils::markup_escape(FS(_F("Double click to edit. CTRL + click to open.")));
        std::string str = "<a href=\"" + url + "\"> " + url + "</a> \n" + "<span size=\"smaller\"><i> " + explanation +
                          " </i></span>";
        gtk_label_set_markup(this->label, str.c_str());
    } else {
        gtk_label_set_text(this->label, this->link->getUrl().c_str());
    }
}

void LinkPopover::positionPopover() {
    if (!this->link || !this->rect.has_value()) {
        return;
    }

    XojPageView* pageView = view->getViewFor(view->getCurrentPage());
    if (!pageView) {
        return;
    }
    auto pos = pageView->getPixelPosition();
    auto q = pageView->getXournal()->getScrollHandling()->getPosition();
    auto zoom = pageView->getZoom();
    auto r = this->rect.value();
    GdkRectangle rect{round_cast<int>(pos.x - q.x + r.x * zoom), round_cast<int>(pos.y - q.y + r.y * zoom),
                      round_cast<int>(r.width * zoom), round_cast<int>(r.height * zoom)};
    gtk_popover_set_pointing_to(this->popover.get(), &rect);
}

void LinkPopover::linkTo(Link* link) {
    this->link = link;
    updateLabel();
    updateRect();
    positionPopover();
}

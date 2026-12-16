#include "AbstractSidebarPage.h"

AbstractSidebarPage::AbstractSidebarPage(Control* control): control(control) {}

AbstractSidebarPage::~AbstractSidebarPage() = default;

void AbstractSidebarPage::selectPageNr(size_t page, size_t pdfPage) {}

auto AbstractSidebarPage::getControl() -> Control* { return this->control; }

void AbstractSidebarPage::setTmpDisabled(bool disabled) {
    gtk_widget_set_cursor_from_name(this->getWidget(), disabled ? "wait" : nullptr);
    gtk_widget_set_sensitive(this->getWidget(), !disabled);
}

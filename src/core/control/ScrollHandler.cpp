#include "ScrollHandler.h"

#include <memory>        // for __shared_ptr_access
#include <shared_mutex>  // for shared_lock

#include <glib.h>  // for g_error

#include "control/NavigationHistory.h"    // for NavigationHistory
#include "control/zoom/ZoomControl.h"     // for ZoomControl
#include "gui/MainWindow.h"               // for MainWindow
#include "gui/XournalView.h"              // for XournalView
#include "gui/sidebar/Sidebar.h"          // for Sidebar
#include "gui/widgets/SpinPageAdapter.h"  // for SpinPageAdapter
#include "model/Document.h"               // for Document
#include "model/LinkDestination.h"        // for LinkDestination
#include "model/XojPage.h"                // for XojPage
#include "util/Util.h"                    // for npos

#include "Control.h"  // for Control

ScrollHandler::ScrollHandler(Control* control): control(control) {}

ScrollHandler::~ScrollHandler() = default;

void ScrollHandler::goToPreviousPage() {
    if (MainWindow* win = this->control->getWindow()) {
        const size_t currentPage = win->getXournal()->getCurrentPage();
        if (currentPage > 0) {
            scrollToPage(currentPage - 1);
        }
    }
}

void ScrollHandler::goToNextPage() {
    if (this->control->getWindow()) {
        scrollToPage(this->control->getWindow()->getXournal()->getCurrentPage() + 1);
    }
}

void ScrollHandler::goToLastPage() {
    if (this->control->getWindow()) {
        const size_t pageCount = this->control->getDocument()->getPageCount();
        if (pageCount == 0) {
            return;
        }
        size_t lastPage = pageCount - 1;
        if (this->control->getCurrentPageNo() != lastPage) {
            this->control->getNavigationHistory()->recordNavPoint();
        }
        scrollToPage(lastPage);
    }
}

void ScrollHandler::goToFirstPage() {
    if (this->control->getWindow()) {
        if (this->control->getCurrentPageNo() != 0) {
            this->control->getNavigationHistory()->recordNavPoint();
        }
        scrollToPage(0);
    }
}

void ScrollHandler::scrollToPage(const PageRef& page, XojPdfRectangle rect) {
    Document* doc = this->control->getDocument();

    doc->lock_shared();
    auto p = doc->indexOf(page);
    doc->unlock_shared();

    if (p != npos) {
        scrollToPage(p, rect);
    }
}

void ScrollHandler::scrollToPage(size_t page, XojPdfRectangle rect) {
    MainWindow* win = this->control->getWindow();
    if (win == nullptr) {
        g_warning("ScrollHandler::scrollToPage(): Window is nullptr!");
        return;
    }

    win->getXournal()->scrollTo(page, rect);
}

void ScrollHandler::jumpToPage(const PageRef& page, XojPdfRectangle rect) {
    Document* doc = this->control->getDocument();

    doc->lock_shared();
    auto p = doc->indexOf(page);
    doc->unlock_shared();

    if (p != npos) {
        jumpToPage(p, rect);
    }
}

void ScrollHandler::jumpToPage(size_t page, XojPdfRectangle rect) {
    this->control->getNavigationHistory()->recordNavPoint();
    scrollToPage(page, rect);
}

void ScrollHandler::scrollToLinkDest(const LinkDestination& dest) {
    size_t pdfPage = dest.getPdfPage();

    if (pdfPage != npos) {
        Document* doc = control->getDocument();
        doc->lock_shared();
        size_t page = doc->findPdfPage(pdfPage);
        doc->unlock_shared();

        if (page == npos) {
            control->askInsertPdfPage(pdfPage);
        } else {
            if (dest.shouldChangeTop()) {
                jumpToPage(page, {dest.getLeft(), dest.getTop(), -1, -1});
            } else {
                if (control->getCurrentPageNo() != page) {
                    jumpToPage(page);
                }
            }
        }
    }
}

void ScrollHandler::scrollToAnnotatedPage(bool next) {
    if (!this->control->getWindow()) {
        return;
    }

    size_t step = next ? size_t(1) : size_t(-1);  // Don't assume blindly that size_t(-1) == npos

    Document* doc = this->control->getDocument();
    size_t targetPage = npos;
    {
        auto lock = std::shared_lock(*doc);
        const size_t pageCount = doc->getPageCount();
        const size_t currentPage = this->control->getCurrentPageNo();
        if (currentPage >= pageCount) {
            return;
        }
        for (size_t i = currentPage + step; i < pageCount && i != size_t(-1); i += step) {
            if (auto page = doc->getPage(i); page && page->isAnnotated()) {
                targetPage = i;
                break;
            }
        }
    }
    if (targetPage != npos) {
        jumpToPage(targetPage);
    }
}

auto ScrollHandler::isPageVisible(size_t page, int* visibleHeight) -> bool {
    if (!this->control->getWindow()) {
        if (visibleHeight) {
            *visibleHeight = 0;
        }
        return false;
    }

    return this->control->getWindow()->getXournal()->isPageVisible(page, visibleHeight);
}

void ScrollHandler::pageChanged(size_t page) {
    if (page == 0) {
        return;
    }
    jumpToPage(page - 1);
}

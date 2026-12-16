#include "PopplerGlibPageBookmarkIterator.h"

#include <poppler-action.h>    // for poppler_action_free
#include <poppler-document.h>  // for poppler_index_iter_free

#include "pdf/popplerapi/PopplerGlibAction.h"  // for PopplerGlibAction

class XojPdfAction;

PopplerGlibPageBookmarkIterator::PopplerGlibPageBookmarkIterator(PopplerIndexIter* iter, PopplerDocument* document,
                                                                 std::shared_ptr<std::mutex> mutex,
                                                                 bool lockAlreadyHeld):
        iter(iter), document(document), mutex(std::move(mutex)) {
    if (document) {
        std::unique_lock<std::mutex> lock;
        if (!lockAlreadyHeld && this->mutex) {
            lock = std::unique_lock<std::mutex>(*this->mutex);
        }
        g_object_ref(document);
    }
}

PopplerGlibPageBookmarkIterator::~PopplerGlibPageBookmarkIterator() {
    std::unique_lock<std::mutex> lock;
    if (this->mutex) {
        lock = std::unique_lock<std::mutex>(*this->mutex);
    }
    if (iter) {
        poppler_index_iter_free(iter);
        iter = nullptr;
    }

    if (document) {
        g_object_unref(document);
        document = nullptr;
    }
}

auto PopplerGlibPageBookmarkIterator::next() -> bool {
    std::unique_lock<std::mutex> lock;
    if (this->mutex) {
        lock = std::unique_lock<std::mutex>(*this->mutex);
    }
    return poppler_index_iter_next(iter);
}

auto PopplerGlibPageBookmarkIterator::isOpen() -> bool {
    std::unique_lock<std::mutex> lock;
    if (this->mutex) {
        lock = std::unique_lock<std::mutex>(*this->mutex);
    }
    return poppler_index_iter_is_open(iter);
}

auto PopplerGlibPageBookmarkIterator::getChildIter() -> XojPdfBookmarkIterator* {
    std::unique_lock<std::mutex> lock;
    if (this->mutex) {
        lock = std::unique_lock<std::mutex>(*this->mutex);
    }
    PopplerIndexIter* child = poppler_index_iter_get_child(iter);
    if (child == nullptr) {
        return nullptr;
    }

    return new PopplerGlibPageBookmarkIterator(child, document, mutex, true);
}

auto PopplerGlibPageBookmarkIterator::getAction() -> XojPdfAction* {
    std::unique_lock<std::mutex> lock;
    if (this->mutex) {
        lock = std::unique_lock<std::mutex>(*this->mutex);
    }
    PopplerAction* action = poppler_index_iter_get_action(iter);

    if (action == nullptr) {
        return nullptr;
    }

    XojPdfAction* result = new PopplerGlibAction(action, document, mutex, true);
    poppler_action_free(action);  // XojPdfAction does not own action.

    return result;
}

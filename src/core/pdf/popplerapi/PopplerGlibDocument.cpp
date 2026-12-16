#include "PopplerGlibDocument.h"

#include <memory>    // for make_shared, unique_ptr
#include <optional>  // for optional

#include <poppler-document.h>  // for poppler_document_get_n_...

#include "util/PathUtil.h"  // for toUri

#include "PopplerGlibPage.h"                  // for PopplerGlibPage
#include "PopplerGlibPageBookmarkIterator.h"  // for PopplerGlibPageBookmark...
#include "filesystem.h"                       // for path

class XojPdfBookmarkIterator;

using std::string;

PopplerGlibDocument::PopplerGlibDocument(): mutex(std::make_shared<std::mutex>()) {}

PopplerGlibDocument::PopplerGlibDocument(const PopplerGlibDocument& doc): document(doc.document), mutex(doc.mutex) {
    if (document) {
        std::lock_guard guard(*mutex);
        g_object_ref(document);
    }
}

PopplerGlibDocument::~PopplerGlibDocument() {
    if (document) {
        std::lock_guard guard(*mutex);
        g_object_unref(document);
        document = nullptr;
    }
}

auto PopplerGlibDocument::clone() const -> std::unique_ptr<XojPdfDocumentInterface> {
    return std::make_unique<PopplerGlibDocument>(*this);
}

void PopplerGlibDocument::assign(XojPdfDocumentInterface* doc) {
    auto* popplerdoc = dynamic_cast<PopplerGlibDocument*>(doc);
    if (!popplerdoc || this == popplerdoc) {
        return;
    }
    if (document) {
        std::lock_guard guard(*mutex);
        g_object_unref(document);
        document = nullptr;
    }

    mutex = popplerdoc->mutex;
    {
        std::lock_guard guard(*mutex);
        document = popplerdoc->document;
        if (document) {
            g_object_ref(document);
        }
    }
}

auto PopplerGlibDocument::equals(XojPdfDocumentInterface* doc) const -> bool {
    auto* popplerdoc = dynamic_cast<PopplerGlibDocument*>(doc);
    if (!popplerdoc) {
        return false;
    }
    std::lock_guard guard(*mutex);
    return document == popplerdoc->document;
}

auto PopplerGlibDocument::save(fs::path const& file, GError** error) const -> bool {
    std::lock_guard guard(*mutex);
    if (document == nullptr) {
        return false;
    }

    auto uri = Util::toUri(file);
    if (!uri) {
        return false;
    }
    return poppler_document_save(document, uri->c_str(), error);
}

auto PopplerGlibDocument::load(fs::path const& file, string password, GError** error) -> bool {
    auto uri = Util::toUri(file);
    if (!uri) {
        return false;
    }

    std::lock_guard guard(*mutex);
    if (document) {
        g_object_unref(document);
    }

    this->document = poppler_document_new_from_file(uri->c_str(), password.c_str(), error);

    return this->document != nullptr;
}

auto PopplerGlibDocument::load(std::unique_ptr<std::string> data, string password, GError** error) -> bool {
    std::lock_guard guard(*mutex);
    if (document) {
        g_object_unref(document);
    }

    GBytes* bytes = g_bytes_new_with_free_func(
            data->data(), data->size(), [](gpointer d) { delete reinterpret_cast<std::string*>(d); }, data.get());
    data.release();  // the string will be deleted with the bytes object
    this->document = poppler_document_new_from_bytes(bytes, password.c_str(), error);
    g_bytes_unref(bytes);  // a reference is now held by the document

    return this->document != nullptr;
}

auto PopplerGlibDocument::isLoaded() const -> bool {
    std::lock_guard guard(*mutex);
    return this->document != nullptr;
}

void PopplerGlibDocument::reset() {
    std::lock_guard guard(*mutex);
    if (document) {
        g_object_unref(document);
        document = nullptr;
    }
}

auto PopplerGlibDocument::getPage(size_t page) const -> XojPdfPageSPtr {
    std::lock_guard guard(*mutex);
    if (document == nullptr) {
        return nullptr;
    }

    PopplerPage* pg = poppler_document_get_page(document, int(page));
    if (pg == nullptr) {
        return nullptr;
    }
    XojPdfPageSPtr pageptr = std::make_shared<PopplerGlibPage>(pg, document, mutex, true);
    g_object_unref(pg);

    return pageptr;
}

auto PopplerGlibDocument::getPageCount() const -> size_t {
    std::lock_guard guard(*mutex);
    if (document == nullptr) {
        return 0;
    }

    return size_t(poppler_document_get_n_pages(document));
}

auto PopplerGlibDocument::getContentsIter() const -> XojPdfBookmarkIterator* {
    std::lock_guard guard(*mutex);
    if (document == nullptr) {
        return nullptr;
    }

    PopplerIndexIter* iter = poppler_index_iter_new(document);

    if (iter == nullptr) {
        return nullptr;
    }

    return new PopplerGlibPageBookmarkIterator(iter, document, mutex, true);
}

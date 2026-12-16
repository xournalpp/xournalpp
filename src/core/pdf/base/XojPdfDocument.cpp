#include "XojPdfDocument.h"

#include <utility>

#include "pdf/base/XojPdfDocumentInterface.h"    // for XojPdfDocumentInterface
#include "pdf/base/XojPdfPage.h"                 // for XojPdfPageSPtr
#include "pdf/popplerapi/PopplerGlibDocument.h"  // for PopplerGlibDocument

#include "filesystem.h"  // for path

class XojPdfBookmarkIterator;

XojPdfDocument::XojPdfDocument(): doc(std::make_unique<PopplerGlibDocument>()) {}

XojPdfDocument::XojPdfDocument(std::unique_ptr<XojPdfDocumentInterface> backend): doc(std::move(backend)) {}

XojPdfDocument::XojPdfDocument(const XojPdfDocument& other) {
    if (other.doc) {
        if (auto cloned = other.doc->clone()) {
            this->doc = std::move(cloned);
        } else {
            this->doc = std::make_unique<PopplerGlibDocument>();
            this->doc->assign(other.doc.get());
        }
    }
}

XojPdfDocument::~XojPdfDocument() = default;

auto XojPdfDocument::operator=(const XojPdfDocument& other) -> XojPdfDocument& {
    if (this == &other) {
        return *this;
    }
    if (!other.doc) {
        this->doc.reset();
        return *this;
    }
    if (auto cloned = other.doc->clone()) {
        this->doc = std::move(cloned);
    } else if (this->doc) {
        this->doc->assign(other.doc.get());
    } else {
        this->doc = std::make_unique<PopplerGlibDocument>();
        this->doc->assign(other.doc.get());
    }
    return *this;
}

auto XojPdfDocument::operator==(const XojPdfDocument& other) const -> bool {
    if (!this->doc && !other.doc) {
        return true;
    }
    if (!this->doc || !other.doc) {
        return false;
    }
    return this->doc->equals(other.doc.get());
}

auto XojPdfDocument::clone() const -> std::unique_ptr<XojPdfDocumentInterface> {
    return doc ? doc->clone() : nullptr;
}

void XojPdfDocument::assign(XojPdfDocumentInterface* other) {
    if (this->doc && other) {
        this->doc->assign(other);
    }
}

auto XojPdfDocument::equals(XojPdfDocumentInterface* other) const -> bool {
    if (!this->doc) {
        return other == nullptr;
    }
    return this->doc->equals(other);
}

auto XojPdfDocument::save(fs::path const& file, GError** error) const -> bool {
    return doc ? doc->save(file, error) : false;
}

auto XojPdfDocument::load(fs::path const& file, std::string password, GError** error) -> bool {
    return doc ? doc->load(file, std::move(password), error) : false;
}

auto XojPdfDocument::load(std::unique_ptr<std::string> data, std::string password, GError** error) -> bool {
    return doc ? doc->load(std::move(data), std::move(password), error) : false;
}

auto XojPdfDocument::isLoaded() const -> bool { return doc ? doc->isLoaded() : false; }

void XojPdfDocument::reset() {
    if (doc) {
        doc->reset();
    }
}

auto XojPdfDocument::getPage(size_t page) const -> XojPdfPageSPtr { return doc ? doc->getPage(page) : nullptr; }

auto XojPdfDocument::getPageCount() const -> size_t { return doc ? doc->getPageCount() : 0; }

auto XojPdfDocument::getContentsIter() const -> XojPdfBookmarkIterator* {
    return doc ? doc->getContentsIter() : nullptr;
}

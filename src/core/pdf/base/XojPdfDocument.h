/*
 * Xournal++
 *
 * PDF Document Container
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <cstddef>  // for size_t
#include <memory>   // for unique_ptr
#include <string>   // for string

#include <glib.h>  // for GError, gpointer, gsize

#include "XojPdfDocumentInterface.h"  // for XojPdfDocumentInterface
#include "XojPdfPage.h"               // for XojPdfPageSPtr
#include "filesystem.h"               // for path

class XojPdfBookmarkIterator;


class XojPdfDocument: XojPdfDocumentInterface {
public:
    XojPdfDocument();
    explicit XojPdfDocument(std::unique_ptr<XojPdfDocumentInterface> backend);
    XojPdfDocument(const XojPdfDocument& doc);
    XojPdfDocument(XojPdfDocument&&) noexcept = default;
    ~XojPdfDocument() override;

public:
    XojPdfDocument& operator=(const XojPdfDocument& doc);
    XojPdfDocument& operator=(XojPdfDocument&&) noexcept = default;
    bool operator==(const XojPdfDocument& doc) const;
    std::unique_ptr<XojPdfDocumentInterface> clone() const override;
    void assign(XojPdfDocumentInterface* doc) override;
    bool equals(XojPdfDocumentInterface* doc) const override;

public:
    bool save(fs::path const& file, GError** error) const override;
    bool load(fs::path const& file, std::string password, GError** error) override;
    bool load(std::unique_ptr<std::string> data, std::string password, GError** error) override;
    bool isLoaded() const override;
    void reset() override;

    XojPdfPageSPtr getPage(size_t page) const override;
    size_t getPageCount() const override;
    XojPdfBookmarkIterator* getContentsIter() const override;

private:
    std::unique_ptr<XojPdfDocumentInterface> doc;
};

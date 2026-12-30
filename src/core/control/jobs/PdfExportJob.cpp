#include "PdfExportJob.h"

#include <memory>   // for unique_ptr, allocator
#include <string>   // for string
#include <utility>  // for move

#include "control/DocumentControl.h"
#include "control/MainControl.h"
#include "control/jobs/BaseExportJob.h"    // for BaseExportJob
#include "model/Document.h"                // for Document
#include "pdf/base/XojPdfExport.h"         // for XojPdfExport
#include "pdf/base/XojPdfExportFactory.h"  // for XojPdfExportFactory
#include "util/PathUtil.h"                 // for clearExtensions
#include "util/i18n.h"                     // for _

PdfExportJob::PdfExportJob(DocumentControl* caller, fs::path filepath): BaseExportJob(caller, _("PDF Export")) {
    this->filepath = std::move(filepath);
}

PdfExportJob::~PdfExportJob() = default;

void PdfExportJob::run() {
    Document* doc = caller->getDocument();

    doc->lock_shared();
    std::unique_ptr<XojPdfExport> pdfe =
            XojPdfExportFactory::createExport(doc, caller->getMainControl()->getProgressListener());
    doc->unlock_shared();

    if (testFilepath(this->filepath) && !pdfe->createPdf(this->filepath, false)) {
        // The path is valid but the export failed...
        this->errorMsg = pdfe->getLastError();
    }
    if (caller->getMainControl()->getWindow()) {
        // Will show putative error message
        callAfterRun();
    }
}

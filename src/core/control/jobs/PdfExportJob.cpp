#include "PdfExportJob.h"

#include <memory>   // for unique_ptr, allocator
#include <mutex>    // for unique_lock
#include <string>   // for string
#include <utility>  // for move

#include "control/Control.h"               // for Control
#include "control/jobs/BaseExportJob.h"    // for BaseExportJob
#include "model/Document.h"                // for Document
#include "pdf/base/XojPdfExport.h"         // for XojPdfExport
#include "pdf/base/XojPdfExportFactory.h"  // for XojPdfExportFactory
#include "util/PathUtil.h"                 // for clearExtensions
#include "util/i18n.h"                     // for _

PdfExportJob::PdfExportJob(Control* control, fs::path filepath): BaseExportJob(control, _("PDF Export")) {
    this->filepath = std::move(filepath);
}

PdfExportJob::~PdfExportJob() = default;

void PdfExportJob::run() {
    Document* doc = control->getDocument();

    doc->lock_shared();
    std::unique_ptr<XojPdfExport> pdfe = XojPdfExportFactory::createExport(doc, control->getProgressListener());
    doc->unlock_shared();

    if (testFilepath(this->filepath)) {
        if (pdfe->createPdf(this->filepath, false)) {
            auto lock = std::unique_lock(*doc);
            doc->setLastPdfExportPath(this->filepath);
        } else {
            this->errorMsg = pdfe->getLastError();
        }
    }
    if (control->getWindow()) {
        // Will show putative error message
        callAfterRun();
    }
}

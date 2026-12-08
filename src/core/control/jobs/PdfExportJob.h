/*
 * Xournal++
 *
 * A job to export PDF
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include "BaseExportJob.h"  // for BaseExportJob
#include "filesystem.h"     // for path

class DocumentControl;

class PdfExportJob: public BaseExportJob {
public:
    PdfExportJob(DocumentControl* caller, fs::path filepath);

protected:
    ~PdfExportJob() override;

public:
    void run() override;
};

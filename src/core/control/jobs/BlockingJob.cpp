#include "BlockingJob.h"

#include <glib.h>  // for g_idle_add

#include "control/DocumentControl.h"
#include "control/MainControl.h"
#include "control/jobs/Job.h"  // for JOB_TYPE_BLOCKING, JobType
#include "gui/MainWindow.h"    // for MainWindow
#include "gui/XournalView.h"   // for XournalView
#include "util/Util.h"         // for execInUiThread
#include "util/glib_casts.h"   // for wrap_for_once_v

BlockingJob::BlockingJob(DocumentControl* caller, const std::string& name): Job(caller) {
    caller->getMainControl()->blockUI(name);
}

BlockingJob::~BlockingJob() {}

void BlockingJob::execute() {
    this->run();

    Util::execInUiThread([control = this->caller->getMainControl()]() { control->unblockUI(); });
}

auto BlockingJob::getType() -> JobType { return JOB_TYPE_BLOCKING; }

#include "XournalScheduler.h"

#include <array>   // for array
#include <deque>   // for _Deque_iterator, deque, operator!=
#include <mutex>   // for lock_guard
#include <string>  // for string

#include "control/jobs/Scheduler.h"  // for JOB_PRIORITY_URGENT, JOB_PRIORIT...

#include "PreviewJob.h"  // for PreviewJob
#include "RenderJob.h"   // for RenderJob

class SidebarPreviewBaseEntry;
class XojPageView;

XournalScheduler::XournalScheduler() { this->name = "XournalScheduler"; }

XournalScheduler::~XournalScheduler() = default;

void XournalScheduler::removeSidebar(SidebarPreviewBaseEntry* preview) {
    // Wait for running jobs to finish: Currently running jobs may still be
    // using `preview`, and, as such, it is not completely removed.
    bool waitForTaskCompletion = true;
    removeSource(preview, JOB_TYPE_PREVIEW, JOB_PRIORITY_HIGH, waitForTaskCompletion);
}

void XournalScheduler::removePage(XojPageView* view) { removeSource(view, JOB_TYPE_RENDER, JOB_PRIORITY_URGENT); }

template <typename Fun>
static void removeJobs(std::deque<Job*>& queue, Fun condition) {
    auto it = queue.begin();

    while (it != queue.end()) {
        if (Job* job = *it; condition(job)) {
            job->deleteJob();

            it = queue.erase(it);

            job->unref();
            job = nullptr;
        } else {
            ++it;
        }
    }
}

void XournalScheduler::removeAllJobs() {
    std::lock_guard lock{this->jobQueueMutex};

    for (size_t priority = JOB_PRIORITY_URGENT; priority < JOB_N_PRIORITIES; priority++) {
        std::deque<Job*>& queue = *this->jobQueue[priority];
        // TODO Understand this comment... I don't think it still makes sense to only remove those jobs
        // Only remove PREVIEW and RENDER jobs; we aren't responsible for other types of jobs.
        removeJobs(queue,
                   [](Job* job) { return job->getType() == JOB_TYPE_PREVIEW || job->getType() == JOB_TYPE_RENDER; });
    }
}

void XournalScheduler::removeJobsFor(const DocumentControl* caller) {
    // TODO is this necessary:    std::lock_guard schedulerLock(this->schedulerMutex);
    bool waitForTaskCompletion = false;
    {
        std::lock_guard lock{this->jobQueueMutex};
        for (size_t priority = JOB_PRIORITY_URGENT; priority < JOB_N_PRIORITIES; priority++) {
            std::deque<Job*>& queue = *this->jobQueue[priority];
            removeJobs(queue, [caller](Job* job) { return job->getCaller() == caller; });
        }
        waitForTaskCompletion = this->lastJobPoppedInfo.caller == caller;
    }
    if (waitForTaskCompletion) {
        finishTask();
    }
}

void XournalScheduler::finishTask() { std::lock_guard lock{this->jobRunningMutex}; }

void XournalScheduler::removeSource(void* source, JobType type, JobPriority priority, bool awaitFinishTask) {
    {
        std::lock_guard lock{this->jobQueueMutex};
        std::deque<Job*>& queue = *this->jobQueue[priority];
        removeJobs(queue, [type, source](Job* job) { return job->getType() == type && job->getSource() == source; });

        awaitFinishTask = awaitFinishTask && this->lastJobPoppedInfo.source == source;
    }

    if (awaitFinishTask) {
        // wait until the last job is done so we can be sure we don't access "source"
        finishTask();
    }
}

auto XournalScheduler::existsSource(void* source, JobType type, JobPriority priority) -> bool {
    bool exists = false;
    std::lock_guard lock{this->jobQueueMutex};

    for (Job* job: *this->jobQueue[priority]) {
        if (job->getType() == type && job->getSource() == source) {
            exists = true;
            break;
        }
    }

    return exists;
}

void XournalScheduler::addRepaintSidebar(DocumentControl* caller, SidebarPreviewBaseEntry* preview) {
    if (existsSource(preview, JOB_TYPE_PREVIEW, JOB_PRIORITY_HIGH)) {
        return;
    }

    auto* job = new PreviewJob(caller, preview);
    addJob(job, JOB_PRIORITY_HIGH);
    job->unref();
}

void XournalScheduler::addRerenderPage(DocumentControl* caller, XojPageView* view) {
    if (existsSource(view, JOB_TYPE_RENDER, JOB_PRIORITY_URGENT)) {
        return;
    }

    auto* job = new RenderJob(caller, view);
    addJob(job, JOB_PRIORITY_URGENT);
    job->unref();
}

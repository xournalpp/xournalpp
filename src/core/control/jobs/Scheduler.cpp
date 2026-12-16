#include "Scheduler.h"

#include <algorithm>  // for max
#include <cinttypes>  // for PRId64
#include <cstdint>    // for uint64_t
#include <utility>    // for exchange

#include "control/jobs/Job.h"  // for Job, JOB_TYPE_RENDER
#include "util/Assert.h"       // for xoj_assert
#include "util/glib_casts.h"   // for wrap_for_once_v

#include "config-debug.h"  // for DEBUG_SCHEDULER

#ifdef DEBUG_SCHEDULER
#define SDEBUG g_message
#else
#define SDEBUG(msg, ...)
#endif

Scheduler::Scheduler() {
    this->name = "Scheduler";

    // Queue
    this->jobQueue[JOB_PRIORITY_URGENT] = &this->queueUrgent;
    this->jobQueue[JOB_PRIORITY_HIGH] = &this->queueHigh;
    this->jobQueue[JOB_PRIORITY_LOW] = &this->queueLow;
    this->jobQueue[JOB_PRIORITY_NONE] = &this->queueNone;
}

Scheduler::~Scheduler() {
    SDEBUG("Destroy scheduler");

    stop();

    guint timerIdToRemove = 0;
    {
        std::lock_guard lock{this->jobQueueMutex};
        timerIdToRemove = std::exchange(this->jobRenderThreadTimerId, 0);
        this->blockRenderZoomTime = 0;

        Job* job = nullptr;
        while ((job = getNextJobLocked()) != nullptr) {
            job->unref();
        }
    }

    if (timerIdToRemove != 0) {
        g_source_remove(timerIdToRemove);
    }
}

void Scheduler::start() {
    SDEBUG("Starting scheduler");
    g_return_if_fail(this->renderLane.thread == nullptr && this->backgroundLane.thread == nullptr);

    {
        std::lock_guard lock{this->jobQueueMutex};
        this->threadRunning = true;
    }

    const std::string renderName = name + "-render";
    const std::string bgName = name + "-bg";
    this->renderLane.thread =
            g_thread_new(renderName.c_str(), reinterpret_cast<GThreadFunc>(renderThreadCallback), this);
    this->backgroundLane.thread =
            g_thread_new(bgName.c_str(), reinterpret_cast<GThreadFunc>(backgroundThreadCallback), this);
}

void Scheduler::stop() {
    SDEBUG("Stopping scheduler");

    {
        std::lock_guard lock{this->jobQueueMutex};
        if (!this->threadRunning && this->renderLane.thread == nullptr && this->backgroundLane.thread == nullptr) {
            return;
        }
        this->threadRunning = false;
    }
    this->renderLane.queueCond.notify_all();
    this->backgroundLane.queueCond.notify_all();

    if (this->renderLane.thread) {
        g_thread_join(this->renderLane.thread);
        this->renderLane.thread = nullptr;
    }
    if (this->backgroundLane.thread) {
        g_thread_join(this->backgroundLane.thread);
        this->backgroundLane.thread = nullptr;
    }
}

void Scheduler::addJob(Job* job, JobPriority priority) {
    SDEBUG("Adding job...");
    const bool isRender = (job->getType() == JOB_TYPE_RENDER);
    if (isRender) {
        this->renderJobsEnqueuedCount.fetch_add(1, std::memory_order_relaxed);
    }

    {
        std::lock_guard lock{this->jobQueueMutex};

        job->ref();
        this->jobQueue[priority]->push_back(job);
    }

    SDEBUG("add job: %" PRId64 "; type: %" PRId64, (uint64_t)job, (uint64_t)job->getType());
    if (isRender) {
        this->renderLane.queueCond.notify_one();
    } else {
        this->backgroundLane.queueCond.notify_one();
    }
}

auto Scheduler::getNextJobLocked() -> Job* {
    for (size_t i = JOB_PRIORITY_URGENT; i < JOB_N_PRIORITIES; i++) {
        std::deque<Job*>& queue = *this->jobQueue[i];
        if (!queue.empty()) {
            Job* job = queue.front();
            queue.pop_front();
            xoj_assert(job != nullptr);
            return job;
        }
    }
    return nullptr;
}

template <typename Pred>
auto Scheduler::getNextMatchingJobLocked(Pred&& pred) -> Job* {
    for (size_t i = JOB_PRIORITY_URGENT; i < JOB_N_PRIORITIES; i++) {
        std::deque<Job*>& queue = *this->jobQueue[i];
        for (auto it = queue.begin(); it != queue.end(); ++it) {
            Job* job = *it;
            if (pred(job)) {
                queue.erase(it);
                xoj_assert(job != nullptr);
                return job;
            }
        }
    }
    return nullptr;
}

bool Scheduler::hasQueuedRenderJobLocked() const {
    for (size_t i = JOB_PRIORITY_URGENT; i < JOB_N_PRIORITIES; i++) {
        for (Job* job: *this->jobQueue[i]) {
            if (job->getType() == JOB_TYPE_RENDER) {
                return true;
            }
        }
    }
    return false;
}

/**
 * Locks the complete scheduler
 */
void Scheduler::lock() {
    this->renderLane.schedulerMutex.lock();
    this->backgroundLane.schedulerMutex.lock();
}

/**
 * Unlocks the complete scheduler
 */
void Scheduler::unlock() {
    this->backgroundLane.schedulerMutex.unlock();
    this->renderLane.schedulerMutex.unlock();
}

#define ZOOM_WAIT_US_TIMEOUT 300000  // 0.3s

guint Scheduler::unblockRerenderZoomLocked() {
    this->blockRenderZoomTime = 0;
    return std::exchange(this->jobRenderThreadTimerId, 0);
}

void Scheduler::blockRerenderZoom() {
    std::lock_guard queueLock(this->jobQueueMutex);
    this->blockRenderZoomTime = g_get_monotonic_time() + ZOOM_WAIT_US_TIMEOUT;
}

void Scheduler::unblockRerenderZoom() {
    guint timerIdToRemove = 0;
    {
        std::lock_guard queueLock(this->jobQueueMutex);
        timerIdToRemove = this->unblockRerenderZoomLocked();
    }

    if (timerIdToRemove != 0) {
        g_source_remove(timerIdToRemove);
    }

    this->renderLane.queueCond.notify_all();
}

void Scheduler::beginZoomGesture() {
    guint timerIdToRemove = 0;
    {
        std::lock_guard queueLock(this->jobQueueMutex);
        this->zoomGestureActive = true;
        timerIdToRemove = this->unblockRerenderZoomLocked();
    }

    if (timerIdToRemove != 0) {
        g_source_remove(timerIdToRemove);
    }

    this->renderLane.queueCond.notify_all();
}

void Scheduler::endZoomGesture() {
    // Pair the state change and wakeup with the worker's wait mutex so a
    // gesture ending between queue inspection and waiting cannot lose its wakeup.
    guint timerIdToRemove = 0;
    {
        std::lock_guard queueLock(this->jobQueueMutex);
        this->zoomGestureActive = false;
        timerIdToRemove = this->unblockRerenderZoomLocked();
    }

    if (timerIdToRemove != 0) {
        g_source_remove(timerIdToRemove);
    }

    this->renderLane.queueCond.notify_all();
}

/**
 * If the Scheduler is blocking because we are zooming and there are render jobs,
 * wake up the render lane when the zoom debounce expires.
 */
auto Scheduler::jobRenderThreadTimer(Scheduler* scheduler) -> bool {
    {
        std::lock_guard queueLock(scheduler->jobQueueMutex);
        scheduler->jobRenderThreadTimerId = 0;
        if (!scheduler->threadRunning) {
            return false;
        }
        const gint64 now = g_get_monotonic_time();
        if (scheduler->blockRenderZoomTime > now) {
            const gint64 remainingUs = scheduler->blockRenderZoomTime - now;
            const guint diffMs = static_cast<guint>(std::max<gint64>(1, (remainingUs + 999) / 1000));
            scheduler->jobRenderThreadTimerId =
                    g_timeout_add(diffMs, xoj::util::wrap_for_once_v<jobRenderThreadTimer>, scheduler);
            return false;
        }
        scheduler->blockRenderZoomTime = 0;
    }

    scheduler->renderLane.queueCond.notify_all();

    return false;
}

auto Scheduler::renderThreadCallback(Scheduler* scheduler) -> gpointer {
    while (true) {
        std::unique_lock schedulerLock{scheduler->renderLane.schedulerMutex};
        SDEBUG("Render Thread: Blocked render lane.");

        Job* job = nullptr;
        {
            std::unique_lock jobLock{scheduler->jobQueueMutex};
            SDEBUG("Render Thread: Locked job queue.");

            if (!scheduler->threadRunning) {
                break;
            }

            bool renderBlocked = scheduler->zoomGestureActive;
            gint64 diffMs = 0;
            if (!renderBlocked && scheduler->blockRenderZoomTime != 0) {
                SDEBUG("Zoom re-render blocking.");
                const gint64 remainingUs = scheduler->blockRenderZoomTime - g_get_monotonic_time();
                if (remainingUs <= 0) {
                    scheduler->blockRenderZoomTime = 0;
                    SDEBUG("Ended zoom re-render blocking.");
                } else {
                    renderBlocked = true;
                    diffMs = std::max<gint64>(1, (remainingUs + 999) / 1000);
                }
            }

            bool hasRenderJobs = false;
            if (renderBlocked) {
                hasRenderJobs = scheduler->hasQueuedRenderJobLocked();
            } else {
                job = scheduler->getNextMatchingJobLocked([](Job* j) { return j->getType() == JOB_TYPE_RENDER; });
            }

            if (job == nullptr) {
                schedulerLock.unlock();

                if (hasRenderJobs && !scheduler->zoomGestureActive && scheduler->jobRenderThreadTimerId == 0) {
                    scheduler->jobRenderThreadTimerId = g_timeout_add(
                            static_cast<guint>(diffMs), xoj::util::wrap_for_once_v<jobRenderThreadTimer>, scheduler);
                }

                if (!scheduler->threadRunning) {
                    break;
                }
                scheduler->renderLane.queueCond.wait(jobLock);
                continue;
            }
        }

        {
            std::lock_guard lock{scheduler->renderLane.jobRunningMutex};
            SDEBUG("do render job: %" PRId64, (uint64_t)job);
            job->execute();
            job->unref();
        }
    }

    SDEBUG("render thread finished");
    return nullptr;
}

auto Scheduler::backgroundThreadCallback(Scheduler* scheduler) -> gpointer {
    while (true) {
        std::unique_lock schedulerLock{scheduler->backgroundLane.schedulerMutex};
        SDEBUG("Background Thread: Blocked background lane.");

        Job* job = nullptr;
        {
            std::unique_lock jobLock{scheduler->jobQueueMutex};
            SDEBUG("Background Thread: Locked job queue.");

            if (!scheduler->threadRunning) {
                break;
            }

            job = scheduler->getNextMatchingJobLocked([](Job* j) { return j->getType() != JOB_TYPE_RENDER; });
            if (job == nullptr) {
                schedulerLock.unlock();
                if (!scheduler->threadRunning) {
                    break;
                }
                scheduler->backgroundLane.queueCond.wait(jobLock);
                continue;
            }
        }

        {
            std::lock_guard lock{scheduler->backgroundLane.jobRunningMutex};
            SDEBUG("do background job: %" PRId64, (uint64_t)job);
            job->execute();
            job->unref();
        }
    }

    SDEBUG("background thread finished");
    return nullptr;
}

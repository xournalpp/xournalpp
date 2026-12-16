/*
 * Xournal++
 *
 * Queue to connect an audio producer and an audio consumer
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

template <typename T>
class AudioQueue {
public:
    static constexpr size_t DEFAULT_INITIAL_CAPACITY = 32768;

    void reset() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            this->streamEnd = false;
            this->head = 0;
            this->count = 0;
            this->sampleRate = -1.0;
            this->channels = 0;
        }
        this->notEmptyCv.notify_all();
        this->notFullCv.notify_all();
    }

    [[nodiscard]] bool empty() const {
        std::lock_guard<std::mutex> lock(mutex);
        return this->count == 0;
    }

    [[nodiscard]] size_t size() const {
        std::lock_guard<std::mutex> lock(mutex);
        return this->count;
    }

    template <typename Iter>
    void emplace(Iter begI, Iter endI) {
        const auto nSigned = std::distance(begI, endI);
        if (nSigned <= 0) {
            return;
        }
        const auto n = static_cast<size_t>(nSigned);

        {
            std::lock_guard<std::mutex> lock(mutex);
            ensureCapacityLocked(this->count + n);

            const size_t cap = this->ring.size();
            const size_t tail = (this->head + this->count) % cap;
            const size_t first = std::min(n, cap - tail);
            std::move(begI, std::next(begI, static_cast<std::ptrdiff_t>(first)),
                      this->ring.begin() + static_cast<std::ptrdiff_t>(tail));
            if (n > first) {
                std::move(std::next(begI, static_cast<std::ptrdiff_t>(first)), endI, this->ring.begin());
            }
            this->count += n;
        }

        this->notEmptyCv.notify_all();
    }

    template <typename InsertIter>
    InsertIter pop(InsertIter insertIter, size_t nSamples) {
        InsertIter ret = insertIter;
        bool popped = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            std::tie(ret, popped) = popLocked(insertIter, nSamples);
        }
        if (popped) {
            this->notFullCv.notify_all();
        }
        return ret;
    }

    template <typename InsertIter>
    std::pair<InsertIter, bool> popAndCheckEnded(InsertIter insertIter, size_t nSamples) {
        InsertIter ret = insertIter;
        bool popped = false;
        bool endedAndEmpty = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            std::tie(ret, popped) = popLocked(insertIter, nSamples);
            endedAndEmpty = this->streamEnd && this->count == 0;
        }
        if (popped) {
            this->notFullCv.notify_all();
        }
        return {ret, endedAndEmpty};
    }

    void signalEndOfStream() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            this->streamEnd = true;
        }
        this->notEmptyCv.notify_all();
        this->notFullCv.notify_all();
    }

    void wakeAll() {
        {
            std::lock_guard<std::mutex> lock(mutex);
        }
        this->notEmptyCv.notify_all();
        this->notFullCv.notify_all();
    }

    /**
     * Blocks until queue size < maxSize, stream ends, or stopPred() returns true.
     * Returns true if space is available and stream has not ended/stopped.
     */
    template <typename Pred>
    bool waitUntilBelow(size_t maxSize, Pred&& stopPred) {
        std::unique_lock<std::mutex> lock(this->mutex);
        this->notFullCv.wait(lock, [&] { return this->count < maxSize || this->streamEnd || stopPred(); });
        return !this->streamEnd && !stopPred();
    }

    bool waitUntilBelow(size_t maxSize) {
        return waitUntilBelow(maxSize, [] { return false; });
    }

    /**
     * Blocks until at least minSamples are queued, stream ends, or stopPred() returns true.
     * Pops up to maxSamples into `out` when available.
     * Returns false when stopped or stream has ended with no remaining samples.
     */
    template <typename OutputContainer, typename Pred>
    bool waitAndPop(OutputContainer& out, size_t minSamples, size_t maxSamples, Pred&& stopPred) {
        out.clear();
        bool popped = false;
        {
            std::unique_lock<std::mutex> lock(this->mutex);
            this->notEmptyCv.wait(lock, [&] { return this->count >= minSamples || this->streamEnd || stopPred(); });
            if (stopPred()) {
                return false;
            }
            if (this->count == 0 && this->streamEnd) {
                return false;
            }
            std::tie(std::ignore, popped) = popLocked(std::back_inserter(out), maxSamples);
        }
        if (popped) {
            this->notFullCv.notify_all();
        }
        return !out.empty() || !hasStreamEnded();
    }

    [[nodiscard]] bool hasStreamEnded() const {
        std::lock_guard<std::mutex> lock(mutex);
        return this->streamEnd;
    }

    void setAudioAttributes(double lSampleRate, unsigned int lChannels) {
        std::lock_guard<std::mutex> lock(mutex);
        this->sampleRate = lSampleRate;
        this->channels = lChannels;
    }

    /**
     * @return a pair of the sample rate and the channel count,
     * std::pair<>::first is the sample rate and std::pair<>::second the channel count.
     */
    [[nodiscard]] std::pair<double, int> getAudioAttributes() const {
        std::lock_guard<std::mutex> lock(mutex);
        return {this->sampleRate, static_cast<int>(this->channels)};
    }

private:
    void ensureCapacityLocked(size_t required) {
        if (this->ring.size() >= required) {
            return;
        }
        const size_t newCap =
                std::max<size_t>({DEFAULT_INITIAL_CAPACITY, this->ring.size() * 2, required});
        std::vector<T> newRing(newCap);
        if (this->count > 0) {
            const size_t cap = this->ring.size();
            const size_t first = std::min(this->count, cap - this->head);
            std::move(this->ring.begin() + static_cast<std::ptrdiff_t>(this->head),
                      this->ring.begin() + static_cast<std::ptrdiff_t>(this->head + first), newRing.begin());
            if (this->count > first) {
                std::move(this->ring.begin(), this->ring.begin() + static_cast<std::ptrdiff_t>(this->count - first),
                          newRing.begin() + static_cast<std::ptrdiff_t>(first));
            }
        }
        this->ring = std::move(newRing);
        this->head = 0;
    }

    template <typename InsertIter>
    std::pair<InsertIter, bool> popLocked(InsertIter insertIter, size_t nSamples) {
        if (this->channels == 0 || this->count == 0) {
            return {insertIter, false};
        }

        const size_t alignedCount = this->count - (this->count % this->channels);
        const size_t toPop = std::min(nSamples, alignedCount);
        if (toPop == 0) {
            return {insertIter, false};
        }

        const size_t cap = this->ring.size();
        const size_t first = std::min(toPop, cap - this->head);
        auto ret = std::move(this->ring.begin() + static_cast<std::ptrdiff_t>(this->head),
                             this->ring.begin() + static_cast<std::ptrdiff_t>(this->head + first), insertIter);
        if (toPop > first) {
            ret = std::move(this->ring.begin(), this->ring.begin() + static_cast<std::ptrdiff_t>(toPop - first), ret);
        }
        this->head = (this->head + toPop) % cap;
        this->count -= toPop;
        return {ret, true};
    }

private:
    mutable std::mutex mutex;
    std::condition_variable notEmptyCv;
    std::condition_variable notFullCv;

    std::vector<T> ring;
    size_t head = 0;
    size_t count = 0;

    double sampleRate{std::numeric_limits<double>::quiet_NaN()};
    uint32_t channels{0};

    bool streamEnd{false};
};

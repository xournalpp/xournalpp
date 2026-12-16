#include "VorbisProducer.h"

#include <algorithm>  // for clamp
#include <cstdio>     // for size_t, SEEK_CUR, SEEK_SET
#include <iterator>   // for begin, end
#include <memory>     // for unique_ptr
#include <string>     // for string
#include <utility>    // for move
#include <vector>     // for vector

#include <glib.h>     // for g_warning
#include <sndfile.h>  // for SF_INFO, sf_seek, sf_count_t, sf_readf...

#include "audio/AudioQueue.h"  // for AudioQueue
#include "audio/SNDFileCpp.h"  // for make_snd_file, xoj
#include "util/StringUtils.h"

using namespace xoj;

constexpr auto sample_buffer_size = size_t{16384U};

VorbisProducer::~VorbisProducer() { this->abort(); }

auto VorbisProducer::start(fs::path const& file, unsigned int timestamp) -> bool {
    abort();
    this->stopProducer.store(false);
    this->seekSeconds.store(0);

    SF_INFO sfInfo{};
    auto sfFile = audio::make_snd_file(file, SFM_READ, &sfInfo);
    if (!sfFile) {
        g_warning("VorbisProducer: input file \"%s\" could not be opened\ncaused by:%s",
                  char_cast(file.u8string().c_str()), sf_strerror(sfFile.get()));
        return false;
    }
    if (sfInfo.channels <= 0 || sfInfo.samplerate <= 0) {
        g_warning("VorbisProducer: invalid audio metadata (channels=%d, samplerate=%d)", sfInfo.channels,
                  sfInfo.samplerate);
        return false;
    }

    const sf_count_t seekPosition = (static_cast<sf_count_t>(sfInfo.samplerate) * static_cast<sf_count_t>(timestamp)) / 1000;

    if (seekPosition < sfInfo.frames) {
        sf_seek(sfFile.get(), seekPosition, SEEK_SET);
    } else {
        g_warning("VorbisProducer: Seeking outside of audio file extent");
    }

    this->audioQueue.setAudioAttributes(sfInfo.samplerate, static_cast<unsigned int>(sfInfo.channels));

    this->producerThread = std::thread([this, sfInfo, sfFile = std::move(sfFile)] {
        sf_count_t numFrames{1};
        size_t const bufferSize{size_t(1024U) * size_t(sfInfo.channels)};
        std::vector<float> sampleBuffer(bufferSize);

        while (!this->stopProducer.load() && numFrames > 0 && !this->audioQueue.hasStreamEnded()) {
            sampleBuffer.resize(bufferSize);
            numFrames = sf_readf_float(sfFile.get(), sampleBuffer.data(), 1024);
            if (numFrames <= 0) {
                break;
            }
            sampleBuffer.resize(size_t(numFrames * sfInfo.channels));

            if (!this->audioQueue.waitUntilBelow(sample_buffer_size,
                                                 [this] { return this->stopProducer.load(); })) {
                break;
            }

            if (const int tmpSeekSeconds = this->seekSeconds.exchange(0); tmpSeekSeconds != 0) {
                const sf_count_t curPos = sf_seek(sfFile.get(), 0, SEEK_CUR);
                if (curPos >= 0) {
                    const sf_count_t delta = static_cast<sf_count_t>(tmpSeekSeconds) * sfInfo.samplerate;
                    const sf_count_t target = std::clamp<sf_count_t>(curPos + delta, 0, sfInfo.frames);
                    sf_seek(sfFile.get(), target, SEEK_SET);
                } else {
                    sf_seek(sfFile.get(), static_cast<sf_count_t>(tmpSeekSeconds) * sfInfo.samplerate, SEEK_CUR);
                }
            }

            this->audioQueue.emplace(begin(sampleBuffer), end(sampleBuffer));
        }
        this->audioQueue.signalEndOfStream();
    });
    return true;
}

void VorbisProducer::abort() {
    this->stopProducer.store(true);
    this->audioQueue.wakeAll();
    // Wait for producer to finish
    stop();
    this->stopProducer.store(false);
}

void VorbisProducer::stop() {
    // Wait for producer to finish
    if (this->producerThread.joinable()) {
        this->producerThread.join();
    }
}

void VorbisProducer::seek(int seconds) { this->seekSeconds.fetch_add(seconds, std::memory_order_relaxed); }

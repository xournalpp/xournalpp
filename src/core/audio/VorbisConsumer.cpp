#include "VorbisConsumer.h"

#include <algorithm>  // for for_each, min, max
#include <cmath>      // for isfinite
#include <cstddef>    // for size_t
#include <memory>     // for unique_ptr
#include <string>     // for string
#include <utility>    // for move
#include <vector>     // for vector

#include <glib.h>     // for g_warning
#include <sndfile.h>  // for SF_INFO, sf_strerror, sf_writ...

#include "audio/AudioQueue.h"           // for AudioQueue
#include "control/settings/Settings.h"  // for Settings
#include "util/StringUtils.h"

#include "SNDFileCpp.h"  // for make_snd_file, xoj

using namespace xoj;

VorbisConsumer::~VorbisConsumer() { this->stop(); }

auto VorbisConsumer::start(fs::path const& file) -> bool {
    join();
    this->stopConsumer.store(false);

    auto [sampleRate, channels] = this->audioQueue.getAudioAttributes();

    if (!std::isfinite(sampleRate) || sampleRate <= 0.0 || channels <= 0) {
        g_warning("VorbisConsumer: Timing issue - Sample rate requested before known");
        return false;
    }

    SF_INFO sfInfo{};
    sfInfo.channels = channels;
    sfInfo.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
    sfInfo.samplerate = static_cast<int>(this->settings.getAudioSampleRate());

    auto sfFile = audio::make_snd_file(file.native(), SFM_WRITE, &sfInfo);
    if (!sfFile) {
        g_warning("VorbisConsumer: output file \"%s\" could not be opened\ncaused by:%s",
                  char_cast(file.u8string().c_str()), sf_strerror(sfFile.get()));
        return false;
    }

    this->consumerThread = std::thread([this, sfFile = std::move(sfFile), channels = channels] {
        const auto bufferSize = static_cast<size_t>(64) * static_cast<size_t>(channels);
        std::vector<float> buffer;
        buffer.reserve(bufferSize);
        const float audioGain = static_cast<float>(this->settings.getAudioGain());

        while (this->audioQueue.waitAndPop(buffer, bufferSize, bufferSize,
                                           [this] { return this->stopConsumer.load(); })) {
            if (buffer.empty()) {
                continue;
            }
            if (audioGain != 1.0f) {
                std::for_each(begin(buffer), end(buffer), [audioGain](float& val) { val *= audioGain; });
            }
            sf_writef_float(sfFile.get(), buffer.data(),
                            std::min<sf_count_t>(static_cast<sf_count_t>(buffer.size()) / channels, 64));
        }
    });
    return true;
}

void VorbisConsumer::join() {
    // Join the consumer thread to wait for completion
    if (this->consumerThread.joinable()) {
        this->consumerThread.join();
    }
}

void VorbisConsumer::stop() {
    // Stop consumer after draining or waking immediately if needed
    this->audioQueue.signalEndOfStream();
    join();
}

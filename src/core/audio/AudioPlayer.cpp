#include "AudioPlayer.h"

#include "audio/AudioQueue.h"                // for AudioQueue
#include "audio/DeviceInfo.h"                // for DeviceInfo
#include "audio/PortAudioConsumer.h"         // for PortAudioConsumer
#include "audio/VorbisProducer.h"            // for VorbisProducer
#include "control/MainControl.h"             // for MainControl
#include "control/actions/ActionDatabase.h"  // for ActionDatabase
#include "gui/MainWindow.h"                  // for MainWindow

class Settings;

AudioPlayer::AudioPlayer(MainControl& control, const Settings& settings):
        control(control),
        settings(settings),
        audioQueue(std::make_unique<AudioQueue<float>>()),
        portAudioConsumer(std::make_unique<PortAudioConsumer>(*this, *audioQueue)),
        vorbisProducer(std::make_unique<VorbisProducer>(*audioQueue)) {}

AudioPlayer::~AudioPlayer() { this->stop(); }

auto AudioPlayer::start(fs::path const& file, unsigned int timestamp) -> bool {
    // Start the producer for reading the data
    bool status = this->vorbisProducer->start(file, timestamp);

    // Start playing
    if (status) {
        status = status && this->play();
    }

    return status;
}

auto AudioPlayer::isPlaying() -> bool { return this->portAudioConsumer->isPlaying(); }

void AudioPlayer::pause() {
    if (!this->portAudioConsumer->isPlaying()) {
        return;
    }

    // Stop playing audio
    this->portAudioConsumer->stopPlaying();
}

auto AudioPlayer::play() -> bool {
    if (this->portAudioConsumer->isPlaying()) {
        return false;
    }

    return this->portAudioConsumer->startPlaying();
}

void AudioPlayer::disableAudioPlaybackButtons() {
    if (this->audioQueue->hasStreamEnded()) {
        auto* actionDB = this->control.getActionDatabase();
        actionDB->enableAction(Action::AUDIO_PAUSE_PLAYBACK, false);
        actionDB->enableAction(Action::AUDIO_STOP_PLAYBACK, false);
        actionDB->enableAction(Action::AUDIO_SEEK_FORWARDS, false);
        actionDB->enableAction(Action::AUDIO_SEEK_BACKWARDS, false);
        actionDB->setActionState(Action::AUDIO_PAUSE_PLAYBACK, false);
    }
}

void AudioPlayer::stop() {
    disableAudioPlaybackButtons();
    // Stop playing audio
    this->portAudioConsumer->stopPlaying();

    this->audioQueue->signalEndOfStream();

    // Abort libsox
    this->vorbisProducer->abort();

    // Reset the queue for the next playback
    this->audioQueue->reset();
}

void AudioPlayer::seek(int seconds) {
    // set seek flag here in vorbisProducer
    this->vorbisProducer->seek(seconds);
}

auto AudioPlayer::getOutputDevices() -> std::vector<DeviceInfo> { return this->portAudioConsumer->getOutputDevices(); }

auto AudioPlayer::getSettings() const -> const Settings& { return this->settings; }

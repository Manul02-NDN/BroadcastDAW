/*
 * Linux headless / CrossLink Direct AudioDevice backend for BroadcastDAW CLI.
 * On Linux, BroadcastDAW runs in CrossLink Direct SHM + BroadcastDAW_ChronoAV_v1 mode.
 */
#include "audio_device.hpp"

namespace daw::io {

struct AudioDevice::Impl {
    bool open = false;
    bool running = false;
};

AudioDevice::AudioDevice() : impl_(std::make_unique<Impl>()) {}
AudioDevice::~AudioDevice() { close(); }

bool AudioDevice::open(const DeviceConfig &, DeviceCallback, std::string &err) {
    err = "physical audio device open is not used in Linux headless/CrossLink Direct mode";
    return false;
}

bool AudioDevice::start(std::string &err) {
    err = "audio device not open";
    return false;
}

void AudioDevice::stop() {
    if (impl_) impl_->running = false;
}

void AudioDevice::close() {
    if (impl_) {
        impl_->running = false;
        impl_->open = false;
    }
}

bool AudioDevice::is_open() const { return impl_ && impl_->open; }
bool AudioDevice::running() const { return impl_ && impl_->running; }
uint32_t AudioDevice::inputs() const { return 0u; }
uint32_t AudioDevice::outputs() const { return 0u; }
uint32_t AudioDevice::block() const { return 0u; }
std::string AudioDevice::describe() const { return "Linux CrossLink Direct (headless)"; }
uint64_t AudioDevice::xruns() const { return 0u; }
uint64_t AudioDevice::callbacks() const { return 0u; }

std::vector<DeviceInfo> AudioDevice::list() {
    return {};
}

} /* namespace daw::io */

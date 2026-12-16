#pragma once
#include "session.hpp"
#if JUCE_WINDOWS
#include <juce_audio_devices/juce_audio_devices.h>
#endif
#include "core/playback/aligned_player.hpp"

namespace desktop {
#if JUCE_WINDOWS
class Output final : private AudioIODeviceCallback, private AudioIODeviceType::Listener {
public:
    void rescan() {
        close();
        if (type) type->removeListener(this);
        type.reset(AudioIODeviceType::createAudioIODeviceType_WASAPI(WASAPIDeviceMode::shared));
        if (type) {
            type->scanForDevices();
            type->addListener(this);
        }
        stale = false;
    }
    bool deviceListStale() const { return stale.load(); }
    StringArray devices() const { return type && !stale.load() ? type->getDeviceNames(false) : StringArray{}; }
    String backend() const { return type ? type->getTypeName() : "Audio"; }
    String open(const String& name, const ClipSet& clips) {
        close();
        if (!type || stale.load() || name.isEmpty() || !devices().contains(name))
            return tr("请选择明确的试听输出设备。");
        device.reset(type->createDevice(name, {}));
        if (!device) return tr("无法打开选择的输出设备。");
        BigInteger outputs;
        const int n = jmin(2, device->getOutputChannelNames().size());
        if (n < 1) { close(); return tr("设备没有可用的输出通道。"); }
        outputs.setRange(0, n, true);
        auto error = device->open({}, outputs, clips.rate, 0);
        if (error.isNotEmpty()) { close(); return error; }
        if (device->getActiveInputChannels().countNumberOfSetBits() != 0 ||
            device->getCurrentSampleRate() != clips.rate ||
            device->getActiveOutputChannels().countNumberOfSetBits() == 0) {
            close();
            return tr("设备不支持片段采样率或未能以仅输出方式打开。未切换到默认设备。");
        }
        std::array<voxgleam::playback::Clip, 4> tracks{};
        for (int i = 0; i < clips.count; ++i)
            tracks[static_cast<size_t>(i)] = {clips.at(i), static_cast<size_t>(clips.length)};
        if (!player.prepare(tracks.data(), static_cast<size_t>(clips.count), static_cast<unsigned>(clips.rate))) {
            close(); return tr("试听音轨未对齐。");
        }
        expectedRate = clips.rate;
        lost = false;
        device->start(this);
        if (!device->isPlaying() || lost.load()) {
            close(); return tr("试听输出未启动。请重新选择设备。");
        }
        return {};
    }
    bool opened() const { return device != nullptr; }
    bool failed() const { return stale.load() || lost.load() || (device && (!device->isOpen() || !device->isPlaying())); }
    void close() {
        player.setPlaying(false);
        if (device) {
            device->stop();
            device->close();
            device.reset();
        }
        lost = false;
    }
    ~Output() override { close(); if (type) type->removeListener(this); }
    voxgleam::playback::AlignedPlayer player;
private:
    void audioDeviceListChanged() override { stale = true; lost = true; }
    void audioDeviceAboutToStart(AudioIODevice* deviceAboutToStart) override {
        if (deviceAboutToStart->getCurrentSampleRate() != expectedRate ||
            deviceAboutToStart->getActiveInputChannels().countNumberOfSetBits() != 0)
            lost = true;
    }
    void audioDeviceStopped() override { lost = true; }
    void audioDeviceError(const String&) override { lost = true; }
    void audioDeviceIOCallbackWithContext(const float* const*, int in,
      float* const* outputs, int channels, int frames, const AudioIODeviceCallbackContext&) override {
        if (lost.load() || in != 0) {
            for (int c=0; c<channels; ++c)
                if (outputs[c]) FloatVectorOperations::clear(outputs[c], frames);
            if (in != 0) lost = true;
            return;
        }
        player.render(outputs, static_cast<size_t>(channels), static_cast<size_t>(frames));
    }
    std::unique_ptr<AudioIODeviceType> type;
    std::unique_ptr<AudioIODevice> device;
    double expectedRate{};
    std::atomic<bool> lost{false}, stale{false};
};
#else
// The Windows release uses an explicit WASAPI endpoint. Keep the cloud build
// analysis-only: JUCE's ALSA scanner can probe capture devices while listing.
class Output final {
public:
    void rescan() {}
    bool deviceListStale() const { return false; }
    StringArray devices() const { return {}; }
    String backend() const { return "Off"; }
    String open(const String&, const ClipSet&) { return tr("此构建没有启用本机输出。"); }
    bool opened() const { return false; }
    bool failed() const { return false; }
    void close() { player.setPlaying(false); }
    voxgleam::playback::AlignedPlayer player;
};
#endif
}

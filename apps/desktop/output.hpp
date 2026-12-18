#pragma once
#include "session.hpp"
#if JUCE_WINDOWS
#include <juce_audio_devices/juce_audio_devices.h>
#include "windows_output_choice.hpp"
#endif
#include "core/playback/aligned_player.hpp"
#if JUCE_WINDOWS && defined(VOXGLEAM_ENABLE_WINDOWS_ANALYSIS_QUIESCENCE_RECEIPT) && VOXGLEAM_ENABLE_WINDOWS_ANALYSIS_QUIESCENCE_RECEIPT
#include "analysis_output_quiescence.hpp"
#define VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_ 1
#endif

namespace desktop {
#if JUCE_WINDOWS
class Output final : private AudioIODeviceCallback, private AudioIODeviceType::Listener {
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
    analysisOutput::OwnedPreview observed_;
#endif
public:
    void rescan() {
        close();
        if (type) type->removeListener(this);
        type.reset(AudioIODeviceType::createAudioIODeviceType_WASAPI(WASAPIDeviceMode::shared));
        scannedOutputs.clear();
        stale = false; // Do not clear an invalidation delivered after the scan.
        if (type) {
            type->addListener(this);
            type->scanForDevices();
            scannedOutputs=type->getDeviceNames(false);
        }
    }
    bool deviceListStale() const { return stale.load(); }
    StringArray devices() const {
        StringArray selectable;
        if (!type || stale.load()) return selectable;
        // A JUCE WASAPI presentation name is a lookup key, not an endpoint ID.
        // Never offer an ambiguous lookup (e.g. a literal numbered-name collision).
        for (const auto& name : scannedOutputs)
            if (windowsOutput::uniqueRow(scannedOutputs,name)>=0) selectable.add(name);
        return selectable;
    }
    String backend() const { return type ? type->getTypeName() : "Audio"; }
    String open(const String& name, const ClipSet& clips) {
        close();
        const int row=windowsOutput::uniqueRow(scannedOutputs,name);
        if (!type || stale.load() || row<0 || type->getDeviceNames(false)!=scannedOutputs)
            return tr("输出设备列表已变化或名称不唯一。请刷新后重新选择。");
        if (clips.count<1 || clips.count>4 || clips.length<1)
            return tr("试听音轨未对齐。");
        // JUCE indexes the input names even for its empty "no input" key.
        // A driver with a blank capture label would make that key ambiguous.
        if (!windowsOutput::noInputMatch(type->getDeviceNames(true),String{}))
            return tr("输入设备名称为空，无法确认仅输出模式。未打开设备。");
        device.reset(type->createDevice(name, {}));
        if (!device) return tr("无法打开选择的输出设备。");
        // For the pinned JUCE WASAPI backend, getIndexOfDevice looks up the
        // created object's endpoint ID rather than looking up its display name.
        const auto sameOutput=[&] {
            return type->getIndexOfDevice(device.get(),true)<0 &&
                windowsOutput::confirmed(row,type->getIndexOfDevice(device.get(),false),
                type->getDeviceNames(false)==scannedOutputs,stale.load() || lost.load());
        };
        if (!sameOutput()) { close(); return tr("所选输出已变化。请刷新后重新选择。"); }
        BigInteger outputs;
        const int n = jmin(2, device->getOutputChannelNames().size());
        if (n < 1) { close(); return tr("设备没有可用的输出通道。"); }
        outputs.setRange(0, n, true);
        auto error = device->open({}, outputs, clips.rate, 0);
        if (error.isNotEmpty()) { close(); return error; }
        if (!sameOutput()) { close(); return tr("所选输出已变化。请刷新后重新选择。"); }
        if (device->getActiveInputChannels().countNumberOfSetBits() != 0 ||
            device->getCurrentSampleRate() != clips.rate ||
            device->getActiveOutputChannels().countNumberOfSetBits() == 0) {
            close();
            return tr("设备不支持片段采样率或未能以仅输出方式打开。未切换到默认设备。");
        }
        std::array<voxgleam::playback::Clip, 4> tracks{};
        for (int i = 0; i < clips.count; ++i)
            tracks[static_cast<size_t>(i)] = {clips.at(i), static_cast<size_t>(clips.length)};
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        if (!observed_.prepare(tracks.data(), static_cast<size_t>(clips.count), static_cast<unsigned>(clips.rate))) {
#else
        if (!player.prepare(tracks.data(), static_cast<size_t>(clips.count), static_cast<unsigned>(clips.rate))) {
#endif
            close(); return tr("试听音轨未对齐。");
        }
        expectedRate = clips.rate;
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.begin(device.get(),static_cast<unsigned>(device->getActiveOutputChannels().countNumberOfSetBits()));
#endif
        device->start(this);
        if (!device->isPlaying() || !sameOutput()) {
            close(); return tr("试听输出未启动。请重新选择设备。");
        }
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        if (!failed()) observed_.didStart(device.get());
        else observed_.fault();
#endif
        return {};
    }
    bool opened() const { return device != nullptr; }
    bool failed() const { return stale.load() || lost.load() || (device && (!device->isOpen() || !device->isPlaying())); }
    void close() {
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.retire();
#endif
        player.setPlaying(false);
        if (device) {
            device->stop();
            device->close();
            device.reset();
        }
        lost = false;
    }
    ~Output() override { close(); if (type) type->removeListener(this); }
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
    analysisOutput::OwnedPreview::Controls player=observed_.controls();
    // Read-only and owner-thread only; this does not poll a device for
    // drain, create a route, or release one. Native lifecycle remains below.
    [[nodiscard]] std::optional<analysisOutput::QuiescenceReceipt> quiescenceReceipt() const {
        const auto* messages=MessageManager::getInstanceWithoutCreating();
        if (!messages || !messages->isThisTheMessageThread() || !opened() || failed()) return {};
        const auto proof=observed_.receipt();
        return failed() ? std::nullopt : proof;
    }
#else
    voxgleam::playback::AlignedPlayer player;
#endif
private:
    void audioDeviceListChanged() override {
        stale = true; lost = true;
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.fault();
#endif
    }
    void audioDeviceAboutToStart(AudioIODevice* deviceAboutToStart) override {
        const bool healthy=deviceAboutToStart->getCurrentSampleRate()==expectedRate &&
            deviceAboutToStart->getActiveInputChannels().countNumberOfSetBits()==0;
        if (!healthy) lost = true;
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.aboutToStart(deviceAboutToStart,healthy,
            static_cast<unsigned>(deviceAboutToStart->getActiveOutputChannels().countNumberOfSetBits()));
#endif
    }
    void audioDeviceStopped() override {
        lost = true;
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.fault();
#endif
    }
    void audioDeviceError(const String&) override { audioDeviceStopped(); }
    void audioDeviceIOCallbackWithContext(const float* const*, int in,
      float* const* outputs, int channels, int frames, const AudioIODeviceCallbackContext&) override {
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        if (!analysisOutput::validCallbackMetadata(outputs,in,channels,frames)) {
            observed_.fault();
            return; // Before touching even the lost/input-fault buffer path.
        }
#endif
        if (stale.load() || lost.load() || in != 0) {
            for (int c=0; c<channels; ++c)
                if (outputs[c]) FloatVectorOperations::clear(outputs[c], frames);
            if (in != 0) lost = true;
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
            observed_.fault();
#endif
            return;
        }
#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
        observed_.render(outputs,static_cast<size_t>(channels),static_cast<size_t>(frames));
#else
        player.render(outputs, static_cast<size_t>(channels), static_cast<size_t>(frames));
#endif
    }
    StringArray scannedOutputs; // Replaced only on an explicit message-thread refresh.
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

#if defined(VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_)
#undef VOXGLEAM_OBSERVE_WIN_ANALYSIS_OUTPUT_
#endif

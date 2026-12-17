#pragma once
#if defined(__APPLE__) && (!defined(VOXGLEAM_ENABLE_MAC_LIVE_RACK) || !VOXGLEAM_ENABLE_MAC_LIVE_RACK)
#include "session.hpp"
#include "mac_endpoint_picker.hpp"
#include "core/playback/mac_auhal_output.hpp"

namespace desktop {

// Candidate host adapter for the Analysis page, not the live rack. The
// UI must use itemId(i) and pass getSelectedId(), never getText() or a
// default ordinal. Failed close keeps opened()==true to block handoff.
class MacAnalysisOutput final {
    using Endpoint=voxgleam::rack::mac_endpoints::Endpoint;
    using Lease=voxgleam::playback::mac_output::Lease;
    struct Item { int key; Endpoint device; };
    Lease lease_;
    voxgleam::playback::mac_output::Unit unit_;
    juce::StringArray labels_;
    std::vector<Item> rows_;
    int sequence_{};
    bool stale_{};
public:
    voxgleam::playback::AlignedPlayer& player=lease_.player;
    ~MacAnalysisOutput() { (void)close(); }
    bool close() noexcept {
        lease_.stop();
        if (!unit_.close() || !lease_.retire()) { stale_=true; return false; }
        return true;
    }
    void rescan() {
        labels_.clear();
        rows_.clear();
        if (!close()) return;
        using namespace voxgleam::rack::mac_endpoints;
        const auto snapshot=readSnapshot({});
        stale_=!snapshot.ok;
        for (const auto& row:snapshot.rows) {
            if (sequence_==std::numeric_limits<int>::max()) break;
            if (!snapshot.lookup(Side::output,row.object) || !Lease::supported(row)) continue;
            const auto name=mac_picker::displayName(row);
            if (name.isEmpty()) continue;
            labels_.add(juce::String(labels_.size()+1)+"  "+name+tr(" · ")+mac_picker::description(row,Side::output));
            rows_.push_back({++sequence_,row});
        }
    }
    juce::StringArray devices() const { return stale_?juce::StringArray{}:labels_; }
    int itemId(int index) const {
        return !stale_ && index>=0 && index<labels_.size()?rows_[static_cast<std::size_t>(index)].key:0;
    }
    juce::String backend() const { return "Core Audio"; }
    bool opened() const noexcept { return lease_.open(); }
    bool deviceListStale() const noexcept { return stale_ || lease_.lost(); }
    bool failed() noexcept {
        if (opened() && (!unit_.running() || lease_.lost())) {
            lease_.stop();
            stale_=true;
        }
        return stale_;
    }
    juce::String open(int selectedId,std::shared_ptr<const ClipSet> clips) {
        if (opened() || stale_ || !clips || selectedId<=0) return tr("请刷新并明确选择输出设备。");
        if (clips->count<1 || clips->count>4 || clips->length<=0) return tr("无可试听的音轨。");
        for (int i=0;i<clips->count;++i) {
            const auto& lane=clips->lanes[static_cast<std::size_t>(i)];
            if (lane.getNumChannels()!=1 || lane.getNumSamples()!=clips->length)
                return tr("试听音轨未对齐。");
        }
        for (const auto& item:rows_) {
            if (item.key!=selectedId) continue;
            const auto token=lease_.prepare(item.device,voxgleam::rack::mac_endpoints::readSnapshot({}),clips);
            if (token && unit_.start(item.device,static_cast<unsigned>(clips->rate),token) &&
                !lease_.lost()) return {};
            stale_=true;
            return close()?tr("设备已变化或格式不支持。请重新选择输出。"):
                           tr("输出尚未确认断开，请重试断开。");
        }
        return tr("输出设备列表已失效，请重新选择。");
    }
};

}
#endif

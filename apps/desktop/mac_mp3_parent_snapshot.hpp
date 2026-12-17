#pragma once
// Opt-in parent-only MP3 file preparation. No decoder or subprocess executes here.
#include "apps/desktop/apple_mp3_waveform_candidate.hpp"
#include "core/rack/mp3_preview_worker_wire.hpp"
#include <memory>

#if defined(VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE) && VOXGLEAM_ENABLE_APPLE_MP3_WAVEFORM_CANDIDATE
namespace voxgleam::desktop::mp3_parent {
namespace native=apple_preview_detail;
namespace codec=apple_mp3_candidate::detail;
namespace wire=rack::mp3_worker;

class PickedSnapshot final {
public:
    PickedSnapshot(const PickedSnapshot&)=delete;
    PickedSnapshot& operator=(const PickedSnapshot&)=delete;

    // The caller must supply the explicit chooser's exact path, a non-reused
    // job generation, and its stop source. This must run off the UI thread.
    [[nodiscard]] static std::unique_ptr<PickedSnapshot> prepare(
            const std::filesystem::path& picked,std::uint64_t id,std::stop_token stop={}) {
        if(!id || stop.stop_requested()) return {};
        codec::require(native::extension(picked)==".mp3","expected a local MP3 file");
        native::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                                       IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
        auto out=std::unique_ptr<PickedSnapshot>(new PickedSnapshot(picked,id,stop));
        const codec::Deadline deadline(stop);
        deadline.checkpoint();
        out->source_.open(picked);
        out->bytes_=codec::snapshot(out->source_,deadline);
        out->source_.unchanged(picked);
        const auto probe=codec::inspect(out->bytes_,stop);
        deadline.checkpoint();
        codec::require(probe && codec::coherent(out->bytes_,*probe.layout),"MP3 outside the strict frame subset");
        const auto& l=*probe.layout;
        out->media_={l.rate,l.channels,static_cast<std::uint32_t>(l.nominalPcmFrames)};
        const auto packet=wire::encodeRequest({id,static_cast<std::uint32_t>(out->bytes_.size())});
        codec::require(packet.has_value(),"MP3 worker request rejected");
        out->packet_=*packet;
        out->source_.unchanged(picked);
        deadline.checkpoint();
        return out;
    }

    [[nodiscard]] const wire::Request& packet() const noexcept { return packet_; }
    [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return bytes_; }
    [[nodiscard]] wire::Media expected() const noexcept { return media_; }

    // Serialized and one-shot. Call only after supervisor has positively
    // confirmed one exact reply, EOF, successful exit and child retirement.
    // Current supplies the still-active generation, not an echoed child ID.
    template<class Current>
    [[nodiscard]] std::optional<rack::BackingPreview> accept(
            std::span<const std::uint8_t> reply,Current&& liveJob) noexcept try {
        if(consumed_) return {};
        consumed_=true;
        if(stop_.stop_requested() || liveJob()!=id_) return {};
        const auto wave=wire::decodeReply(reply,id_,media_);
        if(!wave) return {};
        native::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,
                                       IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
        source_.unchanged(picked_);
        if(stop_.stop_requested() || liveJob()!=id_) return {};
        using Clock=std::filesystem::file_time_type::clock;
        const auto m=std::chrono::sys_seconds(std::chrono::seconds(source_.initial.st_mtimespec.tv_sec))
                    +std::chrono::nanoseconds(source_.initial.st_mtimespec.tv_nsec);
        const auto stamp=std::chrono::time_point_cast<Clock::duration>(Clock::from_sys(m));
        const app::SourceRevision rev{source_.size(),stamp,media_.rate,32,kAudioFormatMPEGLayer3,
                                      media_.channels,0,media_.frames};
        rack::BackingPreview preview{picked_,{media_.rate,32,kAudioFormatMPEGLayer3,media_.channels,media_.frames,rev}};
        preview.left=wave->left;
        preview.right=wave->right;
        return preview;
    } catch(...) { return {}; }

private:
    PickedSnapshot(std::filesystem::path picked,std::uint64_t id,std::stop_token stop)
        : picked_(std::move(picked)),id_(id),stop_(stop) { source_.stop=stop; }
    const std::filesystem::path picked_;
    const std::uint64_t id_;
    const std::stop_token stop_;
    native::LocalFile source_;
    std::vector<std::uint8_t> bytes_;
    wire::Request packet_{};
    wire::Media media_{};
    bool consumed_{};
};
}
#endif

// Standalone synthetic fixture only: reuse the exact read-only fixed-self worker.
#define main vgNativeProofChild
#include "tests/desktop/vg_mac_mp3_worker_lifecycle_proof.cpp"
#undef main

namespace voxgleam::desktop {
namespace {
std::atomic<std::size_t> cancelBytes{},leaveBytes{};
std::atomic_bool badRejected{};
}
bool nativeRackProofRejected() {return badRejected.load();}
bool nativeRackProofReady(bool leaving) {
    return (leaving?leaveBytes:cancelBytes).load(std::memory_order_acquire)==8;
}
rack::BackingPreview nativeRackProofRead(const std::filesystem::path& p,std::stop_token stop,
        std::atomic<unsigned>& cancelled,std::atomic<unsigned>& left,std::atomic<unsigned>& expired) {
    const auto name=p.filename().string();
    const bool bad=name=="wrong-magic.mp3", cancel=name=="cancel.mp3",
               leave=name=="leave.mp3", timeout=name=="timeout.mp3";
    require(bad || cancel || leave || timeout || name=="replacement.mp3","not a synthetic picker intent");
    const TrustedImage image;
    Snapshot input(image.path().parent_path()/"input",bad?fakeSignature:stereoSeal);
    PreviewOwner owner;
    const auto ticket=owner.next();
    std::atomic<std::size_t> ordinary{};
    auto& observed=cancel?cancelBytes:leave?leaveBytes:ordinary;
    const auto result=superviseMp3(owner,ticket,input,
        cancel || leave || timeout?mpWire::Mode::stallAfterDecode:mpWire::Mode::decode,
        timeout?1200ms:2500ms,observed,stop);
    if (bad) {
        require(result.outcome==Outcome::childFailed && result.reaped && WIFEXITED(result.status) && WEXITSTATUS(result.status)==51 && !result.wave,
                "bad signature did not fail in the child");
        badRejected=true;
        throw app::detail::Invalid("native child rejected the synthetic bad signature");
    }
    if (cancel || leave || timeout) {
        require(observed.load()==8 && result.reaped && WIFSIGNALED(result.status) &&
                WTERMSIG(result.status)==SIGKILL && !result.wave &&
                result.outcome==(timeout?Outcome::timeout:Outcome::cancelled),
                "expected a post-decode stall and bounded native child retirement");
        ++(cancel?cancelled:leave?left:expired);
        throw app::detail::Invalid("native synthetic preview interrupted");
    }
    require(owner.publish(result,input),"native proof did not publish exact preview");
    const auto& wave=*owner.saved();
    const app::SourceRevision revision{input.seal.size,{},wave.media.rate,32,0x6d703320u,
                                       wave.media.channels,0,wave.media.frames};
    rack::BackingPreview accepted{p,{wave.media.rate,32,0x6d703320u,wave.media.channels,
                                    wave.media.frames,revision}};
    for (unsigned i=0;i<rack::backingPreviewBins;++i) {
        accepted.left[i]={wave.left[i].low,wave.left[i].high};
        accepted.right[i]={wave.right[i].low,wave.right[i].high};
    }
    return accepted;
}
}

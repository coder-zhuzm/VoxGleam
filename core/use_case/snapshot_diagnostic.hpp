#pragma once

#include "core/analysis/analyze.hpp"
#include "core/use_case/pcm24_snapshot.hpp"

namespace voxgleam::app {

// Non-default worker route. This smaller budget applies only to diagnostic
// work on a transient snapshot, not to ordinary file import or capture.
inline constexpr unsigned maxSnapshotDiagnosticSeconds=30;

struct SnapshotDiagnostic {
    Pcm24Snapshot::Revision revision;
    SampleRange selection;
    analysis::Result diagnostics;
};

// Keep an owning reference throughout decode and analysis. No file, output
// device, room source, report, or export is consulted or created. The caller
// must still reject results for stale owner/view generations before display.
[[nodiscard]] inline SnapshotDiagnostic diagnoseSnapshot(
        Pcm24Snapshot::Owner snapshot,const Pcm24Snapshot::Revision& expected,
        SampleRange selection,std::stop_token stop={}) {
    detail::checkpoint(stop);
    if(!snapshot || snapshot->revision()!=expected)
        throw detail::Invalid("PCM24 diagnostic source revision mismatch");
    const auto revision=snapshot->revision();
    if(!selection.frameCount || selection.startFrame>=revision.totalFrames ||
       selection.frameCount>revision.totalFrames-selection.startFrame)
        throw detail::Invalid("diagnostic selection outside PCM24 snapshot");
    if(selection.frameCount>std::uint64_t(revision.sampleRate)*maxSnapshotDiagnosticSeconds)
        throw detail::Invalid("select no more than 30 seconds for a snapshot diagnostic");
    auto audio=snapshot->decode(selection,stop);
    auto diagnostics=analysis::analyze(audio.samples,audio.rate,-160.,false,stop);
    detail::checkpoint(stop);
    return {revision,selection,std::move(diagnostics)};
}

} // namespace voxgleam::app

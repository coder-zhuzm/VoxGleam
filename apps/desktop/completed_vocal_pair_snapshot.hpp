#pragma once
#include "apps/desktop/completed_vocal_pair.hpp"
#include "core/recording/native_vocal_pair_evidence.hpp"

#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
namespace voxgleam::desktop::completed_vocal {
// Worker-only handoff after a positive one-shot claim from the mounted owner.
// The worker returns no audio handles; only owned snapshots bound to the
// same saved view. The control thread must still revalidate the view on reply.
[[nodiscard]] inline std::optional<Pair> preparePinnedPair(const Ticket& expected,const Ticket& claimed,
        const raw::Finished& finished,const recording::native_printed_vocal_destination::Evidence& pinned,
        std::stop_token stop={}) noexcept try {
    if (!expected.valid() || claimed!=expected || claimed.lease!=finished.lease ||
        !pinned.matches(finished,pinned.rate()) || stop.stop_requested()) return {};
    auto audio=pinned.readForPair(stop);
    if (!audio) return {};
    return Pair::prepare(expected,{claimed,raw::Drain::closedAndDrained,finished,pinned.rate(),
                pinned.rawPcmSha(),pinned.wetPcmSha()},std::move(audio->rawWav),std::move(audio->wetWav),stop);
} catch (...) { return {}; }
}
#endif

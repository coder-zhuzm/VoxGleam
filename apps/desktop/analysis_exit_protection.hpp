#pragma once

namespace desktop::analysisOutput {

// File protection only. The app's owned Output is not a claim that its
// device is audible, quiet, drained, or closed. Player state is deliberately
// absent: a pause, reset, EOF or zero application buffer cannot release it.
struct HeldOutputQuit {
    bool analysisPage{};
    bool rackDisarmed{};
    bool rackDisconnected{};
    bool ownsAnalysisOutput{};
    bool fileOperation{};
    bool openDraft{};
    bool dirtyProject{};
};
enum class HeldOutputBlocker { none, fileOperation, openDraft, dirtyProject };

[[nodiscard]] constexpr HeldOutputBlocker protectHeldOutputQuit(HeldOutputQuit state) noexcept {
    if (!state.analysisPage || !state.rackDisarmed || !state.rackDisconnected ||
        !state.ownsAnalysisOutput) return HeldOutputBlocker::none;
    if (state.fileOperation) return HeldOutputBlocker::fileOperation;
    if (state.openDraft) return HeldOutputBlocker::openDraft;
    if (state.dirtyProject) return HeldOutputBlocker::dirtyProject;
    return HeldOutputBlocker::none;
}

}

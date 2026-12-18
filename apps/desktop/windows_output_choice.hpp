#pragma once
#include <limits>

namespace desktop::windowsOutput {
// The pinned WASAPI backend decorates ordinary duplicate names. If the final
// strings still collide, createDevice(name,{}) could silently choose the first.
template<class Names,class Text>
[[nodiscard]] int uniqueRow(const Names& names,const Text& selected) {
    if (selected==Text{}) return -1;
    int row=0, found=-1;
    for (const auto& item : names) {
        if (row==(std::numeric_limits<int>::max)()) return -1;
        if (item==selected) {
            if (found>=0) return -1;
            found=row;
        }
        ++row;
    }
    return found;
}
// JUCE's createDevice does a name lookup for both directions, even when
// the capture key is an empty string. Never accidentally create a duplex route.
template<class Names,class Text>
[[nodiscard]] bool noInputMatch(const Names& names,const Text& unusedInputKey) {
    for (const auto& item : names)
        if (item==unusedInputKey) return false;
    return true;
}
// An index is only meaningful for this single uninvalidated backend scan.
// The resolved row comes from JUCE's endpoint-ID lookup on the created device.
[[nodiscard]] constexpr bool confirmed(int offered,int resolved,bool sameList,bool invalidated) noexcept {
    return offered>=0 && resolved==offered && sameList && !invalidated;
}
}

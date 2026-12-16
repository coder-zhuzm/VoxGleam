#pragma once
#include <memory>

namespace voxgleam::desktop::singleton {

enum class Scope { production, audioLab };
enum class Claim { primary, existingNotified, existingUnreachable, unavailable };

// One native claim from the app entry/main thread, before JUCE or app input.
// Keep a primary's guard alive until the complete app lifecycle returns.
// Non-primary results authorize neither fallback startup nor file forwarding.
// existingNotified is activation evidence, not a guarantee of foreground
// focus, project handling or an acknowledgement over a custom channel.
class LaunchGuard {
public:
    LaunchGuard();
    ~LaunchGuard();
    LaunchGuard(const LaunchGuard&)=delete;
    LaunchGuard& operator=(const LaunchGuard&)=delete;
    Claim claim(Scope) noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace voxgleam::desktop::singleton

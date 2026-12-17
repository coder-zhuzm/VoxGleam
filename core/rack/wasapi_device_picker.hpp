#pragma once
#include "core/rack/wasapi_catalog.hpp"
#include <limits>

namespace voxgleam::rack::wasapi {

// Owner-thread view state. The caller may request exactly one read-only COM
// scan on a worker when the user clicks Refresh. Applying rows never touches
// a device and never opens a stream. A lost/topology notification must be
// forwarded as invalidate(), then the user may explicitly refresh.
class DevicePicker final {
public:
    using Revision=std::uint64_t;
    enum class State { idle, scanning, listed, unavailable, denied, expired };
    // An informational fact supplied by a trusted platform owner, not
    // inferred from enumeration, device label or the user's choice.
    enum class MicrophoneAccess { notChecked, denied, allowed };

    // HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) / E_ACCESSDENIED.
    static constexpr std::uint32_t deniedCode=0x80070005u;

    [[nodiscard]] Revision beginRefresh() noexcept {
        invalidate(State::scanning);
        if (generation_==std::numeric_limits<Revision>::max()) {
            state_=State::unavailable;
            return 0;
        }
        return pending_=++generation_;
    }
    [[nodiscard]] bool accept(Revision revision,Inventory inventory,EndpointCatalog catalog) noexcept {
        if (!revision || revision!=pending_) return false;
        pending_=0;
        if (inventory.status==InventoryStatus::ok) {
            state_=State::listed;
            catalog_=std::move(catalog);
        } else {
            state_=inventory.errorCode==deniedCode?State::denied:State::unavailable;
        }
        return true;
    }
    void invalidate(State reason=State::expired) noexcept {
        pending_=0;
        chosen_={};
        catalog_={};
        access_=MicrophoneAccess::notChecked;
        state_=reason;
    }
    void setMicrophoneAccess(MicrophoneAccess value) noexcept { access_=value; }
    [[nodiscard]] auto microphoneAccess() const noexcept { return access_; }
    [[nodiscard]] auto state() const noexcept { return state_; }
    [[nodiscard]] auto revision() const noexcept { return generation_; }
    [[nodiscard]] auto rows() const & noexcept { return catalog_.previewRows(); }
    std::span<const EndpointPreviewRow> rows() const &&=delete;

    // Slot numbers are one-based for ComboBox integrations. 0 clears an
    // explicit choice. They are scoped to one revision and never persisted.
    [[nodiscard]] bool select(Revision revision,Flow flow,std::size_t slot) noexcept {
        if (state_!=State::listed || revision!=generation_ || !valid(flow)) return false;
        const auto current=rows();
        if (slot && (slot>current.size() || current[slot-1].flow()!=flow)) return false;
        chosen_[leg(flow)]=slot;
        return true;
    }
    [[nodiscard]] std::size_t selected(Flow flow) const noexcept {
        if (state_!=State::listed || !valid(flow)) return 0;
        const auto slot=chosen_[leg(flow)];
        return slot<=rows().size()?slot:0;
    }
    [[nodiscard]] ContainerRelation containerHint() const noexcept {
        const auto in=selected(Flow::capture),out=selected(Flow::playback);
        const auto current=rows();
        return in && out ? current[in-1].relation(current[out-1]):ContainerRelation::unknown;
    }
    [[nodiscard]] static constexpr bool opensAudio() noexcept { return false; }
private:
    static bool valid(Flow flow) noexcept { return flow==Flow::capture || flow==Flow::playback; }
    static std::size_t leg(Flow flow) noexcept { return flow==Flow::capture?0u:1u; }
    Revision generation_{},pending_{};
    EndpointCatalog catalog_;
    std::array<std::size_t,2> chosen_{};
    State state_{State::idle};
    MicrophoneAccess access_{MicrophoneAccess::notChecked};
};

}

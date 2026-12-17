#pragma once
#include "core/rack/route.hpp"
#include <cstddef>

namespace desktop::mac_rack_device {

// Captured and resolved inside the serialized owner refresh. No select() may
// intervene: acceptCatalog() preserves the existing binding only if the exact
// device UID/object/format survives, even if its display ordinal moves.
class RefreshSelection final {
    using Id=voxgleam::rack::Id;
public:
    template<class Owner>
    [[nodiscard]] static RefreshSelection capture(const Owner& owner,Id revision,
            std::size_t device,unsigned physicalInput) noexcept {
        const auto view=owner.view();
        if (!revision || owner.catalogRevision()!=revision || view.mayStop ||
            !device || device!=view.displayedDevice ||
            !physicalInput || physicalInput!=view.physicalInput) return {};
        return {revision,physicalInput};
    }

    template<class Owner>
    [[nodiscard]] std::size_t retainedOrdinal(const Owner& owner,Id accepted,
            std::size_t visibleRows) const noexcept {
        if (!before_ || !accepted || accepted==before_ || owner.catalogRevision()!=accepted) return 0;
        const auto view=owner.view();
        const auto row=view.displayedDevice;
        return !view.mayStop && row && row<=visibleRows && view.physicalInput==physicalInput_ &&
            owner.routeRow(accepted,row).selectable?row:0;
    }

private:
    RefreshSelection() noexcept=default;
    RefreshSelection(Id revision,unsigned physicalInput) noexcept
        : before_(revision),physicalInput_(physicalInput) {}
    Id before_{};
    unsigned physicalInput_{};
};
}

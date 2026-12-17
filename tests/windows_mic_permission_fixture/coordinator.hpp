#pragma once
#include <cstdint>
#include <limits>
#include <optional>

// Synthetic proof only. The owner serializes all events (including callbacks).
// IDs are nonzero generations supplied by the fixture, not OS credentials.
namespace vg_mic_permission_fixture {
using Id = std::uint64_t;
enum class Access { unknown, allowed, denied, promptRequired, notDeclared };
struct Scope {
    Id application, user, capabilityObject, subscription, view, catalog, incarnation, policy;
    bool operator==(const Scope&) const = default;
    [[nodiscard]] bool complete() const {
        return application && user && capabilityObject && subscription &&
               view && catalog && incarnation && policy;
    }
};
struct Attempt {
    Scope scope;
    Id generation;
    bool operator==(const Attempt&) const = default;
};
struct Read {
    Attempt attempt;
    Id generation;
    bool operator==(const Read&) const = default;
};

class Coordinator final {
public:
    Coordinator() = default;
    Coordinator(const Coordinator&) = delete;
    Coordinator& operator=(const Coordinator&) = delete;

    // Called only after successful monitor registration and context review.
    // Any scope replacement invalidates earlier completions but does not retire an outstanding prompt.
    void arm(Scope scope) {
        invalidate();
        if (!stopped_ && scope.complete()) scope_ = scope;
    }
    [[nodiscard]] std::optional<Attempt> explicitRequest() {
        if (!scope_ || pending_) return {};
        accepted_.reset();
        read_.reset();
        if (const auto id = next()) {
            pending_ = Attempt{*scope_, id};
            livePending_ = true;
            return pending_;
        }
        return {};
    }
    // Origin adapter must preserve the immutable token and only report actual terminal results.
    void completed(const Attempt& attempt, Access result) {
        if (!pending_ || *pending_ != attempt) return;
        pending_.reset();
        const bool wasLive = livePending_;
        livePending_ = false;
        if (wasLive && scope_ == attempt.scope && result == Access::allowed)
            accepted_ = attempt;
    }
    [[nodiscard]] std::optional<Read> beginRead() {
        if (!accepted_ || read_) return {};
        if (const auto id = next()) {
            read_ = Read{*accepted_, id};
            return read_;
        }
        return {};
    }
    // Only a matching read issued after the terminal Allowed result counts.
    // True is one synthetic observation, not a permission token or device grant.
    [[nodiscard]] bool checked(const Read& read, Access current) {
        if (!read_ || *read_ != read) return false;
        read_.reset();
        if (current == Access::allowed) return true;
        invalidate();
        return false;
    }
    void accessChanged(Id object, Id subscription) {
        if (scope_ && scope_->capabilityObject == object && scope_->subscription == subscription)
            invalidate(); // never upgrade permission from the event itself
    }
    void invalidate() {
        scope_.reset();
        livePending_ = false;
        accepted_.reset();
        read_.reset();
    }
    void shutdown() {
        stopped_ = true;
        invalidate();
    }
private:
    [[nodiscard]] Id next() {
        if (serial_ == std::numeric_limits<Id>::max()) {
            shutdown();
            return 0;
        }
        return ++serial_;
    }
    std::optional<Scope> scope_;
    std::optional<Attempt> pending_, accepted_;
    std::optional<Read> read_;
    Id serial_{};
    bool livePending_{}, stopped_{};
};
}

#pragma once
#include <voxgleam/chain.hpp>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

namespace voxgleam::recommend::suggestion {

// Local, serialized editor model only. Never call from an audio callback.
// The owner must advance revision on any project/parameter/transport change
// (even a start-stop or undo), and discard the review when replacing a project.
enum class Transport { unknown, stopped, active };
struct Target {
    dsp::Params params{};
    Transport recording{}, streaming{};
    std::uint64_t revision{};
};
enum class Error {
    ok, locked, tooLarge, syntax, unsupportedVersion, forbidden, duplicate,
    outOfRange, noChange, stale, notConfirmed, exhausted
};
enum class Consent { none, confirmedLocally };

struct Preview {
    dsp::Params before, after;
    std::uint64_t revision;
};
using Ticket = std::shared_ptr<const Preview>;
struct Result { Error error; Ticket preview; };

namespace detail {
// A closed suggestion grammar, not a general JSON or Markdown reader.
// Either the bare object or one isolated json fence. ASCII literal keys,
// fixed-point numbers with <=6 decimal places, null for HPF off. No free
// text, paths, plugin IDs, output gain, transport, commands or nested values.
class Reader {
public:
    explicit Reader(std::string_view text) : remaining_(text) {}

    Error read(dsp::Params& proposed) noexcept {
        if (remaining_.size()>4096) return Error::tooLarge;
        trim();
        if (take("```json")) {
            if (!take("\r\n") && !take("\n")) return Error::syntax;
            if (!remaining_.ends_with("\n```")) return Error::syntax;
            remaining_.remove_suffix(4);
        }
        if (!token("{")) return Error::syntax;
        bool version=false, params=false;
        do {
            std::string_view key;
            if (!member(key)) return Error::syntax;
            if (key=="schemaVersion") {
                if (version) return Error::duplicate;
                if (!token("1")) return Error::unsupportedVersion;
                version=true;
            } else if (key=="params") {
                if (params) return Error::duplicate;
                if (auto e=readParams(proposed); e!=Error::ok) return e;
                params=true;
            } else return Error::forbidden;
        } while (token(","));
        if (!version || !params || !token("}")) return Error::syntax;
        trim();
        if (!remaining_.empty()) return Error::syntax;
        return dsp::valid(proposed) ? Error::ok : Error::outOfRange;
    }
private:
    std::string_view remaining_;
    static constexpr std::string_view spaces=" \n\r\t";
    void trim() noexcept {
        const auto first=remaining_.find_first_not_of(spaces);
        if (first==std::string_view::npos) { remaining_={}; return; }
        remaining_.remove_prefix(first);
        remaining_.remove_suffix(remaining_.size()-1-remaining_.find_last_not_of(spaces));
    }
    bool take(std::string_view part) noexcept {
        if (!remaining_.starts_with(part)) return false;
        remaining_.remove_prefix(part.size());
        return true;
    }
    bool token(std::string_view part) noexcept { trim(); return take(part); }
    bool member(std::string_view& key) noexcept {
        if (!token("\"")) return false;
        const auto n=remaining_.find('"');
        if (n==std::string_view::npos) return false;
        key=remaining_.substr(0,n);
        remaining_.remove_prefix(n+1);
        return token(":");
    }
    bool number(double& value) noexcept {
        trim();
        const auto text=remaining_;
        take("-");
        const auto digits=[](std::string_view v) {
            const auto pos=v.find_first_not_of("0123456789");
            return pos==std::string_view::npos ? v.size() : pos;
        };
        const auto whole=digits(remaining_);
        if (!whole || whole>5 || (whole>1 && remaining_.front()=='0')) return false;
        remaining_.remove_prefix(whole);
        if (take(".")) {
            const auto fraction=digits(remaining_);
            if (!fraction || fraction>6) return false;
            remaining_.remove_prefix(fraction);
        }
        const char* end=remaining_.data();
        auto [p,e]=std::from_chars(text.data(),end,value,std::chars_format::fixed);
        return e==std::errc{} && p==end && std::isfinite(value);
    }
    Error readParams(dsp::Params& p) noexcept {
        if (!token("{")) return Error::syntax;
        struct Field { std::string_view name; double* dest; bool seen=false; };
        Field allowed[]={
            {"hpfHz",&p.hpfHz},
            {"eq[0].hz",&p.eq[0].hz}, {"eq[0].q",&p.eq[0].q}, {"eq[0].db",&p.eq[0].db},
            {"eq[1].hz",&p.eq[1].hz}, {"eq[1].q",&p.eq[1].q}, {"eq[1].db",&p.eq[1].db},
            {"comp.thresholdDbfs",&p.comp.thresholdDbfs}, {"comp.ratio",&p.comp.ratio},
            {"comp.attackMs",&p.comp.attackMs}, {"comp.releaseMs",&p.comp.releaseMs},
            {"deEss.hz",&p.deEss.hz}, {"deEss.maxReductionDb",&p.deEss.maxReductionDb}
        };
        do {
            std::string_view key;
            if (!member(key)) return Error::syntax;
            Field* field=nullptr;
            for (auto& entry:allowed) if (entry.name==key) { field=&entry; break; }
            if (!field) return Error::forbidden;
            if (field->seen) return Error::duplicate;
            field->seen=true;
            if (key=="hpfHz" && token("null")) p.hpfHz=0;
            else {
                if (!number(*field->dest)) return Error::syntax;
                if (key=="hpfHz" && p.hpfHz==0) return Error::outOfRange;
            }
        } while (token(","));
        return token("}") ? Error::ok : Error::syntax;
    }
};
} // namespace detail

// A paste can only create an immutable before/after ticket for local review.
// Consent is a separate trusted UI event, never parsed from the paste. No
// automatic/remote write path. A ticket is valid only in this review instance.
class Review final {
public:
    explicit Review(Target& target) noexcept : target_(target) {}
    Review(const Review&)=delete;
    Review& operator=(const Review&)=delete;

    [[nodiscard]] Result stage(std::string_view text) {
        cancel();  // Bad replacement input must not leave an older Apply armed.
        if (!stopped()) return {Error::locked,{}};
        if (!dsp::valid(target_.params)) return {Error::outOfRange,{}};
        auto next=target_.params;
        const auto e=detail::Reader(text).read(next);
        if (e!=Error::ok) return {e,{}};
        if (next==target_.params) return {Error::noChange,{}};
        pending_=std::make_shared<const Preview>(Preview{target_.params,next,target_.revision});
        return {Error::ok,pending_};
    }
    void cancel() noexcept { pending_.reset(); }

    [[nodiscard]] Error apply(const Ticket& displayed, Consent decision) noexcept {
        if (!pending_ || pending_!=displayed) return Error::stale;
        auto ticket=std::move(pending_);
        if (!stopped()) return Error::locked;
        if (decision!=Consent::confirmedLocally) return Error::notConfirmed;
        if (target_.revision!=ticket->revision || target_.params!=ticket->before) return Error::stale;
        // Reserve one further revision for undo. Never wrap to a prior version.
        if (target_.revision>=(std::numeric_limits<std::uint64_t>::max)()-1) return Error::exhausted;
        target_.params=ticket->after;
        ++target_.revision;
        previous_=std::move(ticket);
        return Error::ok;
    }
    [[nodiscard]] Error undo(const Ticket& displayed, Consent decision) noexcept {
        if (!previous_ || previous_!=displayed) return Error::stale;
        if (!stopped()) return Error::locked;
        if (decision!=Consent::confirmedLocally) return Error::notConfirmed;
        if (target_.revision!=previous_->revision+1 || target_.params!=previous_->after)
            return Error::stale;
        cancel();
        target_.params=previous_->before;
        ++target_.revision;
        previous_.reset();
        return Error::ok;
    }
private:
    bool stopped() const noexcept {
        return target_.recording==Transport::stopped && target_.streaming==Transport::stopped;
    }
    Target& target_;
    Ticket pending_, previous_;
};
} // namespace voxgleam::recommend::suggestion

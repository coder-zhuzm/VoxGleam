#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <voxgleam/chain.hpp>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <optional>

namespace vg {
using Params = voxgleam::dsp::Params;

// A writer is serialized with the other non-audio writers. The callback does a
// single bounded read; if it overlaps a write it keeps its prior block's target.
// Each word is atomic (not a racy seqlock over non-atomic data).
class Snapshot {
    using Word = std::uint64_t;
    static_assert(std::atomic<Word>::is_always_lock_free);
    static_assert(sizeof(Params) == sizeof(double) * 14);
    using Words = std::array<Word, sizeof(Params) / sizeof(Word)>;
    std::array<std::atomic<Word>, std::tuple_size_v<Words>> words{};
    std::atomic<Word> sequence{0};
public:
    Snapshot() { publish({}); }
    void publish(const Params& p) noexcept {
        const auto data = std::bit_cast<Words>(p);
        ++sequence;
        for (std::size_t i = 0; i < words.size(); ++i) words[i].store(data[i]);
        ++sequence;
    }
    bool read(Params& p) const noexcept {
        const auto before = sequence.load();
        if ((before & 1u) != 0) return false;
        Words data;
        for (std::size_t i = 0; i < words.size(); ++i) data[i] = words[i].load();
        if (before != sequence.load()) return false;
        p = std::bit_cast<Params>(data);
        return true;
    }
};

// Accept only CLI V1 standalone preset files. No audio, file paths, arbitrary
// metadata, audition gains, or dynamically specified chains are part of V1.
struct Preset {
    juce::String id{"dry"}, json;
    Params p{};
    static constexpr int limit = 4096;
    static std::optional<Preset> parse(const juce::String& text) {
        if (text.isEmpty() || text.length() > limit) return {};
        // Bound recursion before invoking the JSON parser. Our format only
        // contains fixed ASCII field names, IDs, numbers and null.
        int depth = 0, colons = 0;
        bool end = false;
        for (auto c : text) {
            if (juce::CharacterFunctions::isWhitespace(c)) continue;
            if (end || c < 32 || c > 126 || c == 92 || c == 39 || c == 47) return {};
            if (c == 58) ++colons;
            if (c == '{' || c == '[') {
                if (++depth > 6) return {};
            } else if (c == '}' || c == ']') {
                if (--depth < 0) return {};
                end = depth == 0;
            }
        }
        if (!end || colons != 20) return {};
        const auto root = juce::JSON::parse(text);
        const auto has = [](const juce::var& v, std::initializer_list<const char*> names) {
            const auto* obj = v.getDynamicObject();
            if (obj == nullptr || static_cast<int>(names.size()) != obj->getProperties().size()) return false;
            for (auto name : names) if (!v.hasProperty(name)) return false;
            return true;
        };
        const auto num = [](const juce::var& v, double& dest) {
            if (!(v.isDouble() || v.isInt() || v.isInt64())) return false;
            dest = static_cast<double>(v);
            return std::isfinite(dest);
        };
        if (!has(root, {"schemaVersion", "id", "params"}) ||
            !root["schemaVersion"].isInt() || int(root["schemaVersion"]) != 1 ||
            !root["id"].isString()) return {};
        Preset result;
        result.id = root["id"].toString();
        if (result.id != "natural" && result.id != "clear" && result.id != "warm") return {};
        auto& p = result.p;
        const auto& values = root["params"];
        if (!has(values, {"hpfHz", "eq", "comp", "deEss", "outputDb"})) return {};
        const auto& hpf = values["hpfHz"];
        if (!hpf.isVoid() && !num(hpf, p.hpfHz)) return {};
        const auto* eq = values["eq"].getArray();
        if (!eq || eq->size() != 2) return {};
        for (int i = 0; i < 2; ++i) {
            const auto& e = eq->getReference(i);
            auto& band = p.eq[static_cast<std::size_t>(i)];
            if (!has(e, {"hz", "q", "db"}) || !num(e["hz"], band.hz) ||
                !num(e["q"], band.q) || !num(e["db"], band.db)) return {};
        }
        const auto& comp = values["comp"];
        const auto& de = values["deEss"];
        if (!has(comp, {"thresholdDbfs", "ratio", "attackMs", "releaseMs"}) ||
            !num(comp["thresholdDbfs"], p.comp.thresholdDbfs) ||
            !num(comp["ratio"], p.comp.ratio) ||
            !num(comp["attackMs"], p.comp.attackMs) ||
            !num(comp["releaseMs"], p.comp.releaseMs) ||
            !has(de, {"hz", "maxReductionDb"}) ||
            !num(de["hz"], p.deEss.hz) || !num(de["maxReductionDb"], p.deEss.maxReductionDb) ||
            !num(values["outputDb"], p.outputDb) || std::abs(p.outputDb) > 6 ||
            !voxgleam::dsp::valid(p)) return {};
        result.json = text.trim();
        return result;
    }
    static std::optional<Preset> fromFile(const juce::File& f) {
        if (!f.hasFileExtension("json") || !f.existsAsFile() ||
            f.getSize() < 1 || f.getSize() > limit) return {};
        juce::FileInputStream stream(f);
        if (stream.failedToOpen()) return {};
        std::array<char,limit+1> bytes{};
        const auto n = stream.read(bytes.data(), static_cast<int>(bytes.size()));
        if (n <= 0 || n > limit || n != stream.getTotalLength()) return {};
        for (int i = 0; i < n; ++i) if (bytes[i] <= 0) return {};
        return parse(juce::String::fromUTF8(bytes.data(), n));
    }
};
} // namespace vg

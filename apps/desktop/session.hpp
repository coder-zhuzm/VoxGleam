#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "core/use_case/offline.hpp"
#include <array>
#include <memory>

namespace desktop {
namespace api = voxgleam::app;
namespace fs = std::filesystem;
using namespace juce;
inline String tr(const char* utf8) { return String::fromUTF8(utf8); }
inline fs::path nativePath(const File& f) {
#if JUCE_WINDOWS
    return fs::path(f.getFullPathName().toWideCharPointer().getAddress());
#else
    return fs::path(f.getFullPathName().toRawUTF8());
#endif
}
inline File asFile(const fs::path& p) {
#if JUCE_WINDOWS
    return File(String(p.c_str()));
#else
    return File(String::fromUTF8(p.c_str()));
#endif
}
inline bool wav(const File& f) { return f.hasFileExtension("wav") && f.existsAsFile(); }
inline std::unique_ptr<AudioFormatReader> reader(const File& f) {
    auto stream = f.createInputStream();
    if (!stream) throw std::runtime_error("WAV is not readable");
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> result(format.createReaderFor(stream.release(), true));
    if (!result || (result->numChannels != 1 && result->numChannels != 2) || result->lengthInSamples <= 0)
        throw std::runtime_error("Expected a readable mono or stereo WAV");
    return result;
}
struct Source {
    api::SourceInfo info;
    std::array<std::array<float, 720>, 2> peaks{};
};
inline Source scan(const File& f, std::stop_token stop) {
    Source s{api::inspectWav(nativePath(f))};
    auto input = reader(f);
    if (input->lengthInSamples != static_cast<int64>(s.info.totalFrames)
        || input->sampleRate != s.info.sampleRate || input->numChannels != s.info.channels)
        throw std::runtime_error("WAV metadata changed. Reopen the file.");
    AudioBuffer<float> buffer(static_cast<int>(s.info.channels), 512);
    for (size_t i = 0; i < s.peaks[0].size() && !stop.stop_requested(); ++i) {
        const auto from = s.info.totalFrames * i / s.peaks[0].size();
        const auto to = s.info.totalFrames * (i + 1) / s.peaks[0].size();
        const int count = static_cast<int>(std::min<uint64_t>(512, to - from));
        if (count == 0) continue;
        if (!input->read(&buffer, 0, count, static_cast<int64>(from + (to - from - count) / 2), true, s.info.channels == 2))
            throw std::runtime_error("Could not read WAV samples");
        for (unsigned ch = 0; ch < s.info.channels; ++ch) {
            const auto peak = buffer.getMagnitude(static_cast<int>(ch), 0, count);
            if (std::isfinite(peak)) s.peaks[ch][i] = jlimit(0.f, 1.f, peak);
        }
    }
    // Bind the drawn range to the same inspected source; do not accept a replaced file.
    if (!stop.stop_requested() && !(api::inspectWav(nativePath(f)).revision == s.info.revision))
        throw std::runtime_error("WAV changed during import. Reopen it.");
    return s;
}
inline var json(const File& f) {
    const auto n = f.getSize();
    if (!f.existsAsFile() || f.isSymbolicLink() || n <= 0 || n > 128 * 1024)
        return {};
    return JSON::parse(f.loadFileAsString());
}
inline std::optional<voxgleam::dsp::Params> preset(const File& session, const String& id) {
    if (id == "dry") return voxgleam::dsp::Params{};
    if (id != "natural" && id != "clear" && id != "warm") return {};
    const auto file = session.getChildFile("preset-" + id + ".json");
    if (file.getSize() > 4096) return {};
    const auto root = json(file);
    if (static_cast<int>(root.getProperty("schemaVersion", 0)) != 1 || root.getProperty("id", {}).toString() != id) return {};
    const auto values = root.getProperty("params", {});
    const auto comp = values.getProperty("comp", {});
    const auto de = values.getProperty("deEss", {});
    const auto num = [](const var& v, double& d) {
        if (!(v.isDouble() || v.isInt() || v.isInt64())) return false;
        d = static_cast<double>(v);
        return std::isfinite(d);
    };
    voxgleam::dsp::Params p;
    const auto hpf = values.getProperty("hpfHz", {});
    if (!values.hasProperty("hpfHz") || (!hpf.isVoid() && !num(hpf, p.hpfHz))) return {};
    const auto eq = values.getProperty("eq", {});
    const auto* bands = eq.getArray();
    if (!bands || bands->size() != 2) return {};
    for (int i = 0; i < 2; ++i) {
        const auto& row = bands->getReference(i);
        auto& band = p.eq[static_cast<size_t>(i)];
        if (!num(row.getProperty("hz", {}), band.hz) ||
            !num(row.getProperty("q", {}), band.q) ||
            !num(row.getProperty("db", {}), band.db)) return {};
    }
    if (!num(comp.getProperty("thresholdDbfs", {}), p.comp.thresholdDbfs) ||
        !num(comp.getProperty("ratio", {}), p.comp.ratio) ||
        !num(comp.getProperty("attackMs", {}), p.comp.attackMs) ||
        !num(comp.getProperty("releaseMs", {}), p.comp.releaseMs) ||
        !num(de.getProperty("hz", {}), p.deEss.hz) ||
        !num(de.getProperty("maxReductionDb", {}), p.deEss.maxReductionDb) ||
        !num(values.getProperty("outputDb", {}), p.outputDb) || std::abs(p.outputDb) > 6 ||
        !voxgleam::dsp::valid(p)) return {};
    return p;
}
struct ClipSet {
    std::array<AudioBuffer<float>, 4> lanes;
    int count{}, length{};
    double rate{};
    const float* at(int i) const { return lanes[static_cast<size_t>(i)].getReadPointer(0); }
};
inline std::unique_ptr<ClipSet> clips(const File& session, std::stop_token stop) {
    auto manifest = json(session.getChildFile("levels.json"));
    const auto* rows = manifest.getProperty("tracks", {}).getArray();
    if (static_cast<int>(manifest.getProperty("schemaVersion", 0)) != 1 || !rows ||
        rows->size() < 2 || rows->size() > 4) throw std::runtime_error("Invalid audition manifest");
    auto result = std::make_unique<ClipSet>();
    const auto samples = static_cast<int64>(manifest.getProperty("sampleCount", 0));
    const auto rate = static_cast<double>(manifest.getProperty("sampleRateHz", 0));
    if (!std::isfinite(rate) || rate < 44100 || rate > 192000 || samples <= 0 || samples > rate * 30)
        throw std::runtime_error("Invalid audition length");
    result->rate = rate;
    result->length = static_cast<int>(samples);
    for (const auto& row : *rows) {
        if (stop.stop_requested()) return {};
        const auto i = result->count;
        const String label = String::charToString(static_cast<juce_wchar>('A' + i));
        const String name = label + ".wav";
        if (row.getProperty("label", {}).toString() != label || row.getProperty("file", {}).toString() != name)
            throw std::runtime_error("Invalid audition lane");
        const auto f = session.getChildFile(name);
        if (f.isSymbolicLink()) throw std::runtime_error("Audition lane is a link");
        auto input = reader(f);
        if (input->lengthInSamples != samples || input->sampleRate != rate || input->numChannels != 1)
            throw std::runtime_error("Audition lanes do not align");
        auto& buffer = result->lanes[static_cast<size_t>(i)];
        buffer.setSize(1, result->length);
        for (int start = 0; start < result->length; start += 16384) {
            if (stop.stop_requested()) return {};
            const auto n = std::min(16384, result->length - start);
            if (!input->read(&buffer, start, n, start, true, false))
                throw std::runtime_error("Cannot decode an audition lane");
        }
        ++result->count;
    }
    return result;
}
inline String value(const var& data, const char* name, const char* units, int decimals = 1) {
    auto v = data.getProperty(name, {});
    if (!(v.isInt() || v.isInt64() || v.isDouble()) || !std::isfinite(static_cast<double>(v)))
        return tr("未测");
    return String(static_cast<double>(v), decimals) + " " + units;
}
inline String timeAt(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) seconds = 0;
    const auto ms = static_cast<int64>(seconds * 1000.);
    return String(ms / 60000).paddedLeft('0', 2) + ":" + String((ms / 1000) % 60).paddedLeft('0', 2)
           + "." + String(ms % 1000).paddedLeft('0', 3);
}
}

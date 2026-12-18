#pragma once
#include "session.hpp"
#include <chrono>
#include <fstream>
#include <sstream>

namespace desktop::project {
using api::detail::Invalid;
constexpr size_t byteLimit = 16 * 1024;
struct Project {
    // All paths are UTF-8, relative to the directory containing this manifest.
    String dryPath, roomPath, dryRevision, roomRevision;
    api::SampleRange range;
    std::optional<unsigned> channel;
    String goal = "natural";
    String history; // historical record only: not a current vote or export permission
};
struct Resolved { File dry, room; };

inline String token(const api::SourceRevision& r) {
    // Same platform/clock ABI, preserve WAV modification times on copy.
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "r1:" << r.fileBytes << ':' << api::detail::fileTimeTick(r.lastWrite) << ':'
      << r.sampleRate << ':' << r.bits << ':' << r.format << ':' << r.channels
      << ':' << r.audioOffset << ':' << r.totalFrames;
    return String(s.str());
}
inline bool isLink(const fs::path& path) {
#if JUCE_WINDOWS
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) throw Invalid("project path is not accessible");
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(fs::symlink_status(path));
#endif
}
inline fs::path stringPath(const String& text) {
#if JUCE_WINDOWS
    return fs::path(text.toWideCharPointer());
#else
    return fs::path(text.toRawUTF8());
#endif
}
inline String pathString(const fs::path& path) {
#if JUCE_WINDOWS
    return String(path.generic_wstring().c_str());
#else
    return String::fromUTF8(path.generic_string().c_str());
#endif
}
inline fs::path normalizedManifestPath(const File& selection) {
    const auto path=nativePath(selection);
    // Resolve directory aliases, but do not follow a symlink in the manifest
    // name itself. read() retains the manifest's existing no-link checks.
    return (fs::canonical(path.parent_path())/path.filename()).lexically_normal();
}
inline bool sameManifestPath(const fs::path& a,const fs::path& b) {
    if (a.empty() || b.empty()) return false;
    if (a==b) return true;
    // On case-insensitive filesystems, two spellings can resolve to the same
    // entry. Do not conflate different relative-source bases or files merely
    // because their paths differ only by case.
    if (!pathString(a.filename()).equalsIgnoreCase(pathString(b.filename()))) return false;
    std::error_code error;
    if (!fs::equivalent(a.parent_path(),b.parent_path(),error) || error) return false;
    return fs::equivalent(a,b,error) && !error;
}
inline fs::path validRelative(const String& text) {
    if (text.isEmpty() || text.getNumBytesAsUTF8() > 2048 || text.containsAnyOf("\\:\"<>|?*") ||
        text.startsWithChar('/') || text.endsWithChar('/') || text.contains("//"))
        throw Invalid("invalid source path in project");
    const auto path = stringPath(text);
    if (path.is_absolute() || path.has_root_path() || path.empty())
        throw Invalid("source path must be relative to the project folder");
    for (const auto& part : path) {
        auto value = pathString(part);
        if (value.isEmpty() || value == "." || value == ".." || value.endsWithChar('.') || value.trim() != value)
            throw Invalid("dot-path or ambiguous filename forbidden in project");
        for (auto c : value) if (c < 32 || c == 127) throw Invalid("control characters in path");
        const auto stem = value.upToFirstOccurrenceOf(".", false, false).toUpperCase();
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" ||
            stem == "CONOUT$" || ((stem.startsWith("COM") || stem.startsWith("LPT")) &&
            stem.length() == 4 && stem.substring(3).containsOnly(tr("0123456789¹²³"))))
            throw Invalid("device names forbidden in project");
    }
    if (!pathString(path.extension()).equalsIgnoreCase(".wav"))
        throw Invalid("project audio must be WAV");
    return path;
}
inline File resolve(const fs::path& base, const String& text) {
    auto path = base;
    for (const auto& part : validRelative(text)) {
        path /= part;
        if (isLink(path)) throw Invalid("links are not allowed in project audio paths");
    }
    if (!fs::is_regular_file(path)) throw Invalid("project audio missing or unreadable");
    return asFile(path);
}
inline Resolved resolved(const File& manifest, const Project& p) {
    const auto base = fs::canonical(nativePath(manifest).parent_path());
    Resolved paths{resolve(base,p.dryPath), {}};
    if (p.roomPath.isNotEmpty()) {
        paths.room = resolve(base,p.roomPath);
        if (fs::equivalent(nativePath(paths.dry),nativePath(paths.room)))
            throw Invalid("dry and room paths must refer to distinct WAV files");
    }
    return paths;
}
inline String relative(const File& manifest, const File& input) {
    const auto base = fs::canonical(nativePath(manifest).parent_path());
    const auto absolute = fs::absolute(nativePath(input)).lexically_normal();
    auto lexical = absolute.lexically_relative(base);
    if (lexical.empty() || *lexical.begin() == "..") {
        // A picker may retain a directory alias above the project (e.g. /var
        // instead of /private/var). Match the first equivalent directory in
        // the input spelling. Keep every subsequent component uncanonicalised
        // so resolve() still rejects file and directory links inside the project.
        auto prefix = absolute.root_path();
        for (const auto& part : absolute.parent_path().relative_path()) {
            prefix /= part;
            std::error_code ec;
            if (fs::equivalent(prefix, base, ec) && !ec) {
                lexical = absolute.lexically_relative(prefix);
                break;
            }
        }
    }
    auto text = pathString(lexical);
    if (text.isEmpty()) throw Invalid("project and audio must share a folder subtree");
    const auto found = resolve(base,text);
    if (!fs::equivalent(nativePath(found),nativePath(input)))
        throw Invalid("source is outside the project folder");
    return text;
}
inline void validate(const Project& p) {
    validRelative(p.dryPath);
    if (p.roomPath.isNotEmpty()) validRelative(p.roomPath);
    const auto revision = [](const String& v) {
        return v.startsWith("r1:") && v.length() > 10 && v.length() <= 160 &&
               v.substring(3).containsOnly("0123456789:-");
    };
    if (!revision(p.dryRevision) || (!p.roomPath.isEmpty() && !revision(p.roomRevision)) ||
        (p.roomPath.isEmpty() && p.roomRevision.isNotEmpty()))
        throw Invalid("invalid project source revision");
    if (!p.range.frameCount || p.range.startFrame > 0x1'0000'0000ULL || p.range.frameCount > 48000ULL * api::maxSelectionSeconds ||
        (p.channel && *p.channel > 1)) throw Invalid("invalid project selection");
    if (p.goal != "natural" && p.goal != "clarity" && p.goal != "warmth")
        throw Invalid("unknown project goal");
    if (p.history.isNotEmpty() && p.history != "none" && p.history != "dry" &&
        p.history != "natural" && p.history != "clear" && p.history != "warm")
        throw Invalid("unknown project history");
}
inline String serialise(const Project& p) {
    validate(p);
    auto obj = std::make_unique<DynamicObject>();
    obj->setProperty("schemaVersion", 1);
    obj->setProperty("dry", p.dryPath);
    obj->setProperty("room", p.roomPath);
    obj->setProperty("dryRevision", p.dryRevision);
    obj->setProperty("roomRevision", p.roomRevision);
    obj->setProperty("startFrame", static_cast<int64>(p.range.startFrame));
    obj->setProperty("frameCount", static_cast<int64>(p.range.frameCount));
    obj->setProperty("channel", p.channel ? static_cast<int>(*p.channel) : -1);
    obj->setProperty("goal", p.goal);
    obj->setProperty("priorChoice", p.history);
    return JSON::toString(var(obj.release()), true) + "\n";
}
inline void shallow(const String& text) {
    bool quoted = false, escape = false;
    int level = 0;
    for (auto c : text) {
        if (quoted) {
            if (escape) { escape = false; continue; }
            if (c == '\\') escape = true;
            else if (c == '"') quoted = false;
        } else {
            if (c == '"') quoted = true;
            else if (c == '{' || c == '[') { if (++level > 2) throw Invalid("project nesting exceeds schema"); }
            else if (c == '}' || c == ']') { if (--level < 0) throw Invalid("invalid project structure"); }
        }
    }
    if (quoted || level != 0) throw Invalid("invalid project structure");
}
inline Project parse(const String& text) {
    if (text.isEmpty() || text.getNumBytesAsUTF8() > byteLimit)
        throw Invalid("invalid project size");
    shallow(text);
    var root;
    if (JSON::parse(text,root).failed() || !root.isObject())
        throw Invalid("invalid project JSON");
    const auto str = [&](const char* key) {
        const auto v = root.getProperty(key, {});
        if (!v.isString()) throw Invalid("invalid project string");
        return v.toString();
    };
    const auto num = [&](const char* key) -> int64 {
        const auto v = root.getProperty(key, {});
        if (!v.isInt() && !v.isInt64()) throw Invalid("invalid project number");
        return static_cast<int64>(v);
    };
    if (num("schemaVersion") != 1) throw Invalid("unknown project schema version");
    Project p;
    p.dryPath=str("dry"); p.roomPath=str("room"); p.dryRevision=str("dryRevision"); p.roomRevision=str("roomRevision");
    const auto start=num("startFrame"), count=num("frameCount"), channel=num("channel");
    if (start<0 || count<=0 || channel<-1 || channel>1) throw Invalid("invalid project range or channel");
    p.range={static_cast<uint64_t>(start),static_cast<uint64_t>(count)};
    if (channel>=0) p.channel=static_cast<unsigned>(channel);
    p.goal=str("goal"); p.history=str("priorChoice");
    // The app writes the sole accepted encoding: reject unknown fields, duplicate
    // keys (JSON's DOM keeps one), unsupported data and noncanonical edits.
    if (serialise(p) != text) throw Invalid("project contains unknown or modified fields");
    return p;
}
inline Project read(const File& manifest) {
    const auto path = nativePath(manifest);
    if (!manifest.hasFileExtension("vgproject") || isLink(path) || !fs::is_regular_file(path))
        throw Invalid("choose a regular VoxGleam project file");
    std::ifstream f(path, std::ios::binary);
    std::array<char, byteLimit+1> buffer{};
    f.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const auto n=f.gcount();
    if (!f.eof() || n<=0 || n>static_cast<std::streamsize>(byteLimit) ||
        std::find(buffer.begin(),buffer.begin()+n,'\0')!=buffer.begin()+n ||
        !juce::CharPointer_UTF8::isValidString(buffer.data(),static_cast<int>(n)))
        throw Invalid("invalid project size or encoding");
    return parse(String::fromUTF8(buffer.data(),static_cast<int>(n)));
}
inline void validateAudio(const Project& p,const Resolved& paths,const Source& s,const std::stop_token& stop) {
    api::detail::checkpoint(stop);
    if (token(s.info.revision)!=p.dryRevision) throw Invalid("dry WAV revision changed since save");
    const auto length=s.info.totalFrames;
    if (p.range.startFrame>=length || p.range.frameCount>length-p.range.startFrame ||
        p.range.frameCount>uint64_t(s.info.sampleRate)*api::maxSelectionSeconds ||
        (s.info.channels==2 && !p.channel) || (p.channel && *p.channel>=s.info.channels))
        throw Invalid("saved range or channel no longer applies");
    if (paths.room != File()) {
        const auto room=api::inspectWav(nativePath(paths.room));
        if (token(room.revision)!=p.roomRevision || room.channels!=1 ||
            room.sampleRate!=s.info.sampleRate || room.totalFrames>uint64_t(room.sampleRate)*api::maxRoomSeconds)
            throw Invalid("room WAV changed or is incompatible");
    }
}
struct Inspection {
    fs::path identity;
    Project manifest;
    Resolved files;
};

inline Inspection inspect(const File& file,const std::stop_token& stop) {
    api::detail::checkpoint(stop);
    const auto identity=normalizedManifestPath(file);
    auto manifest=read(asFile(identity));
    auto files=resolved(asFile(identity),manifest);
    const auto dry=api::inspectWav(nativePath(files.dry));
    validateAudio(manifest,files,Source{dry},stop);
    return {identity,std::move(manifest),std::move(files)};
}
inline bool sameInspection(const Inspection& a,const Inspection& b) {
    return sameManifestPath(a.identity,b.identity) && serialise(a.manifest)==serialise(b.manifest) &&
           nativePath(a.files.dry)==nativePath(b.files.dry) && nativePath(a.files.room)==nativePath(b.files.room);
}
inline void save(const File& manifest, const Project& p,std::stop_token stop={}) {
    api::detail::checkpoint(stop);
    if (!manifest.hasFileExtension("vgproject")) throw Invalid("project extension must be .vgproject");
    auto content=serialise(p);
    const auto out=nativePath(manifest);
    api::detail::Batch scratch(out,false);
    auto part=scratch.create("project.vgproject");
    std::ofstream f(part,std::ios::binary);
    f.exceptions(std::ios::badbit|std::ios::failbit);
    f.write(content.toRawUTF8(),static_cast<std::streamsize>(content.getNumBytesAsUTF8()));
    f.close();
    api::detail::checkpoint(stop);
    api::detail::renameNoReplace(part,out);
}
}

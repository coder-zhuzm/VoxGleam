#pragma once
// Validation only. Not a capability to spawn or to send audio. Caller must
// also authenticate the running helper before disclosing any request bytes.
#if defined(__APPLE__)
#include <Security/Security.h>
#include <filesystem>
#include <string>
#include <string_view>

namespace voxgleam::desktop::mp3_helper {
enum class Preflight { invalidExpectation, badPath, invalidSignature, validStaticSignature };
namespace detail {
inline bool alphaNum(char c) noexcept {
    return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9');
}
inline bool token(std::string_view v) noexcept {
    if(v.empty() || v.size()>128 || !alphaNum(v.front()) || !alphaNum(v.back())) return false;
    for(char c:v) if(!alphaNum(c) && c!='.' && c!='-') return false;
    return true;
}
inline bool team(std::string_view v) noexcept {
    if(v.size()!=10) return false;
    for(char c:v) if(!(c>='A' && c<='Z') && !(c>='0' && c<='9')) return false;
    return true;
}
template<class Ref> struct CF final {
    Ref value{};
    CF() noexcept = default;
    CF(const CF&)=delete;
    CF& operator=(const CF&)=delete;
    ~CF() { if(value) CFRelease(value); }
};
}

// Exact, caller-reviewed app root and helper leaf under Contents/Helpers.
// Requirements must come from trusted build/distribution configuration, never
// from the selected audio, an argument echoed by the helper, or mutable prefs.
// Requires Developer ID Application, not development, ad-hoc, or arbitrary
// same-team signatures. A successful static check is only valid for unchanged
// code: it neither eliminates path races nor authenticates the running peer.
[[nodiscard]] inline Preflight preflight(
        const std::filesystem::path& app,std::string_view helperLeaf,
        std::string_view identifier,std::string_view teamId) noexcept try {
    namespace fs=std::filesystem;
    if(!detail::token(helperLeaf) || !detail::token(identifier) || !detail::team(teamId))
        return Preflight::invalidExpectation;
    if(!app.is_absolute() || app.extension()!=".app" || app!=app.lexically_normal() ||
       fs::canonical(app)!=app || !fs::is_directory(app))
        return Preflight::badPath;
    const auto helper=app/"Contents"/"Helpers"/std::string(helperLeaf);
    if(fs::canonical(helper)!=helper || !fs::is_regular_file(helper))
        return Preflight::badPath;
    const auto path=helper.native();
    if(path.find('\0')!=std::string::npos) return Preflight::badPath;
    detail::CF<CFURLRef> url;
    url.value=CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(path.data()),static_cast<CFIndex>(path.size()),false);
    if(!url.value) return Preflight::badPath;
    detail::CF<SecStaticCodeRef> code;
    if(SecStaticCodeCreateWithPath(url.value,kSecCSDefaultFlags,&code.value)!=errSecSuccess || !code.value)
        return Preflight::invalidSignature;
    const auto reqText=std::string("anchor apple generic and identifier \"")+std::string(identifier)+
        "\" and certificate leaf[subject.OU] = \""+std::string(teamId)+
        "\" and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
        " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists";
    detail::CF<CFStringRef> string;
    string.value=CFStringCreateWithCString(kCFAllocatorDefault,reqText.c_str(),kCFStringEncodingUTF8);
    detail::CF<SecRequirementRef> requirement;
    if(!string.value || SecRequirementCreateWithString(string.value,kSecCSDefaultFlags,&requirement.value)!=errSecSuccess ||
       !requirement.value) return Preflight::invalidSignature;
    const auto flags=static_cast<SecCSFlags>(kSecCSStrictValidate|kSecCSCheckAllArchitectures);
    return SecStaticCodeCheckValidity(code.value,flags,requirement.value)==errSecSuccess
        ? Preflight::validStaticSignature : Preflight::invalidSignature;
} catch(...) { return Preflight::badPath; }
}
#endif

#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace voxgleam::rack::scan {
namespace fs=std::filesystem;
using Ticket=std::uint64_t;
using Uid=std::array<std::uint8_t,16>;
struct Class { Uid uid{}; std::string name; bool operator==(const Class&) const=default; };
constexpr std::size_t maxClasses=64, maxName=256, maxReply=64+maxClasses*(34+2*maxName);
constexpr char resultName[]="reply";

namespace wire {
template<class Char>
inline std::optional<Ticket> ticketDigits(std::basic_string_view<Char> text) {
    constexpr auto max=std::numeric_limits<Ticket>::max();
    // Canonical nonzero decimal ASCII. Validate the original code units,
    // not a narrowed representation of wide command-line arguments.
    if (text.empty() || text.size()>std::numeric_limits<Ticket>::digits10+1 || text.front()=='0') return {};
    Ticket id{};
    for (auto ch:text) {
        if (ch<'0' || ch>'9') return {};
        const auto digit=static_cast<Ticket>(ch-'0');
        if (id>(max-digit)/10) return {};
        id=id*10+digit;
    }
    return id;
}
inline std::optional<Ticket> ticket(std::string_view s) { return ticketDigits(s); }
inline std::optional<Ticket> ticket(std::wstring_view s) { return ticketDigits(s); }
inline char hex(unsigned x) { return "0123456789ABCDEF"[x]; }
inline int nibble(char c) {
    if (c>='0' && c<='9') return c-'0';
    if (c>='A' && c<='F') return c-'A'+10;
    return -1;
}
inline int byte(char a,char b) {
    auto l=nibble(b),h=nibble(a);
    return (l<0 || h<0) ? -1 : 16*h+l;
}
inline bool nonzero(Uid id) { return std::any_of(id.begin(),id.end(),[](auto n){return n!=0;}); }
inline std::optional<Uid> uid(std::string_view s) {
    if (s.size()!=32) return {};
    Uid id{};
    for (unsigned i=0;i<id.size();++i) {
        auto v=byte(s[i*2],s[i*2+1]);
        if (v<0) return {};
        id[i]=static_cast<std::uint8_t>(v);
    }
    return nonzero(id)?std::optional{id}:std::nullopt;
}
inline bool validName(std::string_view s) {
    if (s.empty() || s.size()>maxName) return false;
    for (std::size_t i=0;i<s.size();) {
        auto b=static_cast<unsigned char>(s[i++]);
        if (b<32 || b==127) return false;
        if (b<128) continue;
        if (b<0xc2 || b>0xf4) return false;
        unsigned n=b<0xe0 ? 1 : b<0xf0 ? 2 : 3;
        if (n>s.size()-i) return false;
        const auto lo=static_cast<unsigned char>(s[i]);
        if ((b==0xe0 && lo<0xa0) || (b==0xed && lo>=0xa0) ||
            (b==0xf0 && lo<0x90) || (b==0xf4 && lo>=0x90)) return false;
        for (unsigned k=0;k<n;++k) if ((static_cast<unsigned char>(s[i++])&0xc0)!=0x80) return false;
    }
    return true;
}
inline std::string prefix(Ticket id) { return "VGSCAN1 "+std::to_string(id)+"\n"; }
inline std::optional<std::string> encode(Ticket id,std::span<const Class> rows) {
    if (!id || rows.size()>maxClasses) return {};
    auto result=prefix(id);
    auto append=[&](unsigned char c) { result.push_back(hex(c>>4)); result.push_back(hex(c&15)); };
    for (std::size_t i=0;i<rows.size();++i) {
        auto& row=rows[i];
        if (!nonzero(row.uid) || !validName(row.name)) return {};
        for (std::size_t j=0;j<i;++j) if (row.uid==rows[j].uid) return {};
        for (auto ch:row.uid) append(ch);
        result.push_back(' ');
        for (auto ch:row.name) append(static_cast<unsigned char>(ch));
        result.push_back('\n');
    }
    return result;
}
inline std::optional<std::vector<Class>> decode(Ticket id,std::string_view data) {
    const auto head=prefix(id);
    if (!id || data.size()>maxReply || !data.starts_with(head)) return {};
    data.remove_prefix(head.size());
    std::vector<Class> result;
    while (!data.empty()) {
        const auto end=data.find('\n');
        if (end==data.npos || end<=33 || end>33+2*maxName || data[32]!=' ' ||
            (end-33)%2 || result.size()==maxClasses) return {};
        auto key=uid(data.substr(0,32));
        if (!key || std::any_of(result.begin(),result.end(),[&](const auto& r){return r.uid==*key;}))
            return {};
        Class row{*key,{}};
        for (std::size_t j=33;j<end;j+=2) {
            auto value=byte(data[j],data[j+1]);
            if (value<0) return {};
            row.name.push_back(static_cast<char>(value));
        }
        if (!validName(row.name)) return {};
        result.push_back(std::move(row));
        data.remove_prefix(end+1);
    }
    return result;
}
inline bool write(const fs::path& path,Ticket id,std::span<const Class> rows) {
    const auto bytes=encode(id,rows);
    if (!bytes || !path.is_absolute() || path.filename()!=resultName) return false;
    std::ofstream f(path,std::ios::binary);
    if (!f.write(bytes->data(),static_cast<std::streamsize>(bytes->size()))) return false;
    f.close(); return f.good();
}
inline std::optional<std::vector<Class>> read(const fs::path& path,Ticket id) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path,ec))) return {};
    auto size=fs::file_size(path,ec);
    if (ec || !size || size>maxReply) return {};
    std::string s(static_cast<std::size_t>(size),'\0');
    std::ifstream f(path,std::ios::binary);
    if (!f.read(s.data(),static_cast<std::streamsize>(s.size())) ||
        f.peek()!=std::char_traits<char>::eof() || f.bad()) return {};
    return decode(id,s);
}
inline bool explicitModule(const fs::path& p) {
    if (!p.is_absolute()) return false;
    auto ext=p.extension().u8string();
    for (auto& b:ext) if (b>=u8'A' && b<=u8'Z') b+=u8'a'-u8'A';
    if (ext!=u8".vst3") return false;
    std::error_code ec;
    auto status=fs::symlink_status(p,ec);
    return !ec && (fs::is_regular_file(status)||fs::is_directory(status)) &&
        fs::canonical(p,ec)==p && !ec;
}
}
}

#pragma once
// Bounded JSON envelope parser for this single stdio adapter. Not used by
// Workbench, and not a second implementation of the suggestion grammar.
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace voxgleam::suggestion_mcp {
enum class Kind { object, array, string, number, boolean, nullValue };
struct Value {
    Kind kind{};
    std::string text;
    std::vector<std::pair<std::string,std::size_t>> fields;
};
struct BadJson {};

class JsonFrame final {
    static constexpr std::size_t nodeLimit=160, depthLimit=12;
public:
    explicit JsonFrame(std::string_view text) : input_(text) {
        parse(0);
        blank();
        if (!input_.empty()) throw BadJson{};
    }
    [[nodiscard]] const Value& root() const noexcept { return values_[0]; }
    [[nodiscard]] const Value* get(const Value& v,std::string_view key) const noexcept {
        for (const auto& [name,index]:v.fields)
            if (name==key) return &values_[index];
        return nullptr;
    }
    [[nodiscard]] bool only(const Value& v,std::initializer_list<std::string_view> keys) const noexcept {
        if (v.kind!=Kind::object) return false;
        for (const auto& [name,index]:v.fields) {
            (void)index;
            bool found=false;
            for (const auto key:keys) if (key==name) { found=true; break; }
            if (!found) return false;
        }
        return true;
    }
private:
    std::string_view input_;
    std::array<Value,nodeLimit> values_{};
    std::size_t used_{};

    static bool digit(char c) noexcept { return c>='0' && c<='9'; }
    static unsigned hex(char c) {
        if (digit(c)) return static_cast<unsigned>(c-'0');
        if (c>='a' && c<='f') return static_cast<unsigned>(10+c-'a');
        if (c>='A' && c<='F') return static_cast<unsigned>(10+c-'A');
        throw BadJson{};
    }
    void blank() noexcept {
        constexpr std::string_view ws=" \t\r\n";
        while (!input_.empty() && ws.find(input_.front())!=std::string_view::npos)
            input_.remove_prefix(1);
    }
    bool take(char c) noexcept {
        if (input_.empty() || input_.front()!=c) return false;
        input_.remove_prefix(1);
        return true;
    }
    bool consume(std::string_view literal) noexcept {
        if (!input_.starts_with(literal)) return false;
        input_.remove_prefix(literal.size());
        return true;
    }
    char one() {
        if (input_.empty()) throw BadJson{};
        const auto c=input_.front();
        input_.remove_prefix(1);
        return c;
    }
    std::uint32_t hex4() {
        std::uint32_t n=0;
        for (unsigned k=0;k<4;++k) n=n*16+hex(one());
        return n;
    }
    static void writeUtf8(std::string& s,std::uint32_t code) {
        const auto push=[&](unsigned x){s.push_back(static_cast<char>(x));};
        if (code<0x80) push(code);
        else if (code<0x800) {
            push(0xc0|(code>>6)); push(0x80|(code&0x3f));
        } else if (code<0x10000) {
            push(0xe0|(code>>12)); push(0x80|((code>>6)&0x3f)); push(0x80|(code&0x3f));
        } else {
            push(0xf0|(code>>18)); push(0x80|((code>>12)&0x3f));
            push(0x80|((code>>6)&0x3f)); push(0x80|(code&0x3f));
        }
    }
    void rawUtf8(std::string& s,unsigned first) {
        std::uint32_t cp=0, min=0;
        unsigned following=0;
        if (first>=0xc2 && first<=0xdf) { cp=first&0x1f; min=0x80; following=1; }
        else if (first>=0xe0 && first<=0xef) { cp=first&0xf; min=0x800; following=2; }
        else if (first>=0xf0 && first<=0xf4) { cp=first&0x7; min=0x10000; following=3; }
        else throw BadJson{};
        for (unsigned i=0;i<following;++i) {
            const auto c=static_cast<unsigned char>(one());
            if ((c&0xc0)!=0x80) throw BadJson{};
            cp=(cp<<6)|(c&0x3f);
        }
        if (cp<min || cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) throw BadJson{};
        writeUtf8(s,cp);
    }
    void escaped(std::string& s) {
        switch (const char e=one()) {
            case '\\': case '/': case '"': s.push_back(e); return;
            case 'b': s.push_back('\b'); return;
            case 'f': s.push_back('\f'); return;
            case 'n': s.push_back('\n'); return;
            case 'r': s.push_back('\r'); return;
            case 't': s.push_back('\t'); return;
            case 'u': {
                auto cp=hex4();
                if (cp>=0xd800 && cp<=0xdbff) {
                    if (!consume("\\u")) throw BadJson{};
                    const auto lo=hex4();
                    if (lo<0xdc00 || lo>0xdfff) throw BadJson{};
                    cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00);
                } else if (cp>=0xdc00 && cp<=0xdfff) throw BadJson{};
                writeUtf8(s,cp);
                return;
            }
            default: throw BadJson{};
        }
    }
    std::string string() {
        if (!take('"')) throw BadJson{};
        std::string s;
        for (;;) {
            const auto c=static_cast<unsigned char>(one());
            if (c=='"') return s;
            if (c=='\\') escaped(s);
            else if (c<32) throw BadJson{};
            else if (c<128) s.push_back(static_cast<char>(c));
            else rawUtf8(s,c);
        }
    }
    void digits() {
        if (input_.empty() || !digit(input_.front())) throw BadJson{};
        while (!input_.empty() && digit(input_.front())) input_.remove_prefix(1);
    }
    std::string number() {
        const auto whole=input_;
        (void)take('-');
        if (!take('0')) digits();
        else if (!input_.empty() && digit(input_.front())) throw BadJson{};
        if (take('.')) digits();
        if (take('e') || take('E')) {
            if (!take('+')) (void)take('-');
            digits();
        }
        return std::string(whole.substr(0,whole.size()-input_.size()));
    }
    std::size_t parse(std::size_t depth) {
        blank();
        if (used_==nodeLimit || depth>=depthLimit || input_.empty()) throw BadJson{};
        const auto index=used_++;
        auto& v=values_[index];
        if (take('{')) {
            v.kind=Kind::object;
            blank();
            if (take('}')) return index;
            for (;;) {
                blank();
                auto key=string();
                if (get(v,key)) throw BadJson{}; // Includes equivalent Unicode escapes.
                blank();
                if (!take(':')) throw BadJson{};
                auto child=parse(depth+1);
                v.fields.emplace_back(std::move(key),child);
                blank();
                if (take('}')) return index;
                if (!take(',')) throw BadJson{};
            }
        }
        if (take('[')) {
            v.kind=Kind::array;
            blank();
            if (take(']')) return index;
            for (;;) {
                (void)parse(depth+1); // no array payload is consumed by the tool
                blank();
                if (take(']')) return index;
                if (!take(',')) throw BadJson{};
            }
        }
        if (input_.front()=='"') { v.kind=Kind::string; v.text=string(); }
        else if (consume("true")) { v.kind=Kind::boolean; v.text="true"; }
        else if (consume("false")) { v.kind=Kind::boolean; v.text="false"; }
        else if (consume("null")) v.kind=Kind::nullValue;
        else { v.kind=Kind::number; v.text=number(); }
        return index;
    }
};

// Protocol output needs escaping only for its fixed strings and correlated
// ID (restricted by the adapter); never interpolate suggestion text into it.
inline std::string jsonString(std::string_view s) {
    constexpr std::string_view hex="0123456789abcdef";
    std::string out="\"";
    for (unsigned char c:s) {
        if (c=='"' || c=='\\') { out+='\\'; out+=static_cast<char>(c); }
        else if (c<32) { out+="\\u00"; out+=hex[c>>4]; out+=hex[c&0xf]; }
        else out+=static_cast<char>(c);
    }
    return out+'"';
}
} // namespace voxgleam::suggestion_mcp

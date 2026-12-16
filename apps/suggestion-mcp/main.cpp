// Optional local MCP 2025-11-25 stdio adapter. No listeners, process launches,
// project reads, session URLs, clipboard, audio, or persistent review state.
#include "json_frame.hpp"
#include "core/recommend/suggestion_inspection.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using namespace voxgleam::suggestion_mcp;
constexpr std::string_view protocol="2025-11-25", tool="inspect_offline_suggestion";
constexpr std::string_view explicitIntent="user-provided-preview";
constexpr std::size_t maxFrame=16384;
constexpr std::int64_t maxSafeInteger=9007199254740991;

constexpr std::string_view initResult=R"({"protocolVersion":"2025-11-25","capabilities":{"tools":{"listChanged":false}},"serverInfo":{"name":"voxgleam-offline-review","version":"0.1.0"}})";
constexpr std::string_view listResult=R"({"tools":[{"name":"inspect_offline_suggestion","title":"Review a saved offline suggestion","description":"Only for sanitized suggestion text explicitly supplied by the user. Shows a read-only parameter diff against fixed neutral-v1, not the current project. No action or Apply authority.","inputSchema":{"type":"object","required":["baseline","intent","suggestionText"],"additionalProperties":false,"properties":{"baseline":{"const":"neutral-v1"},"intent":{"const":"user-provided-preview"},"suggestionText":{"type":"string","minLength":1,"maxLength":4096,"description":"Literal offline suggestion JSON, at most 4096 UTF-8 bytes. No audio, files, paths, credentials, or commands."}}},"outputSchema":{"type":"object","required":["schemaVersion","kind","baseline","projectBound","applied","changes"],"additionalProperties":false,"properties":{"schemaVersion":{"const":1},"kind":{"const":"offline-suggestion-dry-run"},"baseline":{"const":"neutral-v1"},"projectBound":{"const":false},"applied":{"const":false},"changes":{"type":"array","maxItems":13,"items":{"type":"object","required":["parameter","before","after"],"additionalProperties":false,"properties":{"parameter":{"enum":["hpfHz","eq[0].hz","eq[0].q","eq[0].db","eq[1].hz","eq[1].q","eq[1].db","comp.thresholdDbfs","comp.ratio","comp.attackMs","comp.releaseMs","deEss.hz","deEss.maxReductionDb"]},"before":{"type":["number","null"]},"after":{"type":["number","null"]}}}}}},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true,"openWorldHint":false},"execution":{"taskSupport":"forbidden"}}]})";

std::string rpcError(std::string_view id,int code,std::string_view message) {
    return "{\"jsonrpc\":\"2.0\",\"id\":"+std::string(id)+",\"error\":{\"code\":"+
           std::to_string(code)+",\"message\":"+jsonString(message)+"}}";
}
std::string rpcResult(std::string_view id,std::string_view result) {
    return "{\"jsonrpc\":\"2.0\",\"id\":"+std::string(id)+",\"result\":"+std::string(result)+"}";
}
bool is(const Value* v,Kind kind) noexcept { return v && v->kind==kind; }
bool equals(const Value* v,std::string_view text) noexcept { return is(v,Kind::string) && v->text==text; }

std::optional<std::string> safeId(const Value& id) {
    if (id.kind==Kind::string) {
        // Opaque correlation ID only; reject path-like/free-text IDs rather
        // than echoing client-supplied identities or other metadata.
        if (id.text.empty() || id.text.size()>64) return {};
        for (unsigned char c:id.text)
            if (!((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') ||
                  c=='_' || c=='-' || c=='.' || c==':')) return {};
        return jsonString(id.text);
    }
    if (id.kind!=Kind::number) return {};
    std::int64_t value=0;
    const auto* end=id.text.data()+id.text.size();
    const auto [last,e]=std::from_chars(id.text.data(),end,value);
    if (e!=std::errc{} || last!=end || value < -maxSafeInteger || value>maxSafeInteger) return {};
    return std::to_string(value);
}
bool acceptableMeta(const JsonFrame& frame,const Value& params) {
    const auto* meta=frame.get(params,"_meta");
    if (!meta) return true;
    if (meta->kind!=Kind::object) return false;
    const auto* version=frame.get(*meta,"io.modelcontextprotocol/protocolVersion");
    // No protocol switching mid-session, no use of any other metadata.
    return !version || equals(version,protocol);
}
bool emptyParams(const JsonFrame& frame,const Value* params) {
    return !params || (frame.only(*params,{"_meta"}) && acceptableMeta(frame,*params));
}
bool validInit(const JsonFrame& frame,const Value* p) {
    if (!p || !frame.only(*p,{"protocolVersion","capabilities","clientInfo","_meta"}) ||
        !acceptableMeta(frame,*p) || !equals(frame.get(*p,"protocolVersion"),protocol) ||
        !is(frame.get(*p,"capabilities"),Kind::object)) return false;
    const auto* info=frame.get(*p,"clientInfo");
    return is(info,Kind::object) && is(frame.get(*info,"name"),Kind::string) &&
           is(frame.get(*info,"version"),Kind::string);
}
std::string toolResult(const Inspection& inspection) {
    // Normal content text is present for older clients; successful structured
    // output uses exactly the same object as the existing offline CLI diff.
    if (!inspection.ok)
        return "{\"content\":[{\"type\":\"text\",\"text\":"+
               jsonString("Suggestion refused: "+inspection.report)+"}],\"isError\":true}";
    return "{\"content\":[{\"type\":\"text\",\"text\":"+jsonString(inspection.report)+
           "}],\"isError\":false,\"structuredContent\":"+inspection.report+"}";
}

class Peer final {
public:
    std::optional<std::string> handle(std::string_view line) {
        try { return message(JsonFrame(line)); }
        catch(const BadJson&) {
            return rpcError("null",-32700,"Malformed or structurally oversized JSON");
        }
    }
private:
    enum class Phase { fresh, awaitingNotice, ready } phase_=Phase::fresh;

    std::optional<std::string> message(const JsonFrame& frame) {
        const auto& object=frame.root();
        const auto* method=frame.get(object,"method");
        const auto* rawId=frame.get(object,"id");
        const auto* p=frame.get(object,"params");
        if (!frame.only(object,{"jsonrpc","id","method","params"}) ||
            !is(method,Kind::string) || method->text.empty() || !equals(frame.get(object,"jsonrpc"),"2.0"))
            return rpcError("null",-32600,"Invalid request envelope");
        if (!rawId) {
            if (method->text=="notifications/initialized" && phase_==Phase::awaitingNotice &&
                emptyParams(frame,p)) phase_=Phase::ready;
            return {}; // Valid notifications are never answered or acted on.
        }
        const auto id=safeId(*rawId);
        if (!id) return rpcError("null",-32600,"Invalid request ID");
        if (method->text=="initialize") {
            if (phase_!=Phase::fresh || !validInit(frame,p))
                return rpcError(*id,-32602,"Expected a fresh 2025-11-25 initialization");
            phase_=Phase::awaitingNotice;
            return rpcResult(*id,initResult);
        }
        if (method->text=="ping")
            return emptyParams(frame,p) ? rpcResult(*id,"{}") : rpcError(*id,-32602,"Invalid ping parameters");
        if (method->text!="tools/list" && method->text!="tools/call")
            return rpcError(*id,-32601,"Method not available");
        if (phase_!=Phase::ready) return rpcError(*id,-32002,"Peer not initialized");
        if (method->text=="tools/list")
            return emptyParams(frame,p) ? rpcResult(*id,listResult) : rpcError(*id,-32602,"No pagination cursor was issued");
        if (!p || !frame.only(*p,{"name","arguments","_meta"}) || !acceptableMeta(frame,*p) ||
            !equals(frame.get(*p,"name"),tool))
            return rpcError(*id,-32602,"Unknown tool or call shape");
        const auto* args=frame.get(*p,"arguments");
        if (!args || !frame.only(*args,{"baseline","intent","suggestionText"}) ||
            !equals(frame.get(*args,"baseline"),baselineName) || !equals(frame.get(*args,"intent"),explicitIntent))
            return rpcError(*id,-32602,"Expected a user-provided neutral offline preview");
        const auto* text=frame.get(*args,"suggestionText");
        if (!is(text,Kind::string) || text->text.empty() || text->text.size()>suggestionLimit)
            return rpcError(*id,-32602,"Expected 1 to 4096 bytes of sanitized suggestion text");
        return rpcResult(*id,toolResult(inspect(text->text)));
    }
};

enum class FrameStatus { complete, eof, truncated, tooLong, ioError };
FrameStatus readFrame(std::string& line) {
    line.clear();
    for (;;) {
        const auto c=std::fgetc(stdin);
        if (c==EOF) {
            if (std::ferror(stdin)) return FrameStatus::ioError;
            return line.empty()?FrameStatus::eof:FrameStatus::truncated;
        }
        if (c=='\n') {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            return FrameStatus::complete;
        }
        // Close immediately on oversize rather than drain an unbounded line.
        if (line.size()==maxFrame) return FrameStatus::tooLong;
        line.push_back(static_cast<char>(c));
    }
}
bool writeFrame(const std::string& line) {
    return std::fwrite(line.data(),1,line.size(),stdout)==line.size() &&
           std::fputc('\n',stdout)!=EOF && std::fflush(stdout)==0;
}
bool binaryStdio() {
#if defined(_WIN32)
    return _setmode(_fileno(stdin),_O_BINARY)!=-1 && _setmode(_fileno(stdout),_O_BINARY)!=-1;
#else
    return true;
#endif
}
} // namespace

int main(int argc,char** argv) try {
    if (argc!=2 || std::string_view(argv[1])!="--local-review-stdio") {
        std::fputs("Usage: voxgleam-suggestion-mcp --local-review-stdio (2025-11-25)\n",stderr);
        return (argc==2 && std::string_view(argv[1])=="--help")?0:2;
    }
    if (!binaryStdio()) return 1;
    Peer peer;
    std::string line;
    for (;;) {
        switch (readFrame(line)) {
            case FrameStatus::eof: return 0;
            case FrameStatus::ioError: return 1;
            case FrameStatus::tooLong:
                (void)writeFrame(rpcError("null",-32000,"Frame exceeds 16384 bytes; stdio closed"));
                return 1;
            case FrameStatus::truncated:
                (void)writeFrame(rpcError("null",-32700,"Incomplete newline-delimited frame"));
                return 1;
            case FrameStatus::complete:
                if (const auto result=peer.handle(line); result && !writeFrame(*result)) return 1;
                break;
        }
    }
} catch (...) {
    std::fputs("Local review stopped.\n",stderr);
    return 1;
}

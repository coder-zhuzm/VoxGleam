// Synthetic source-only fixtures. No sockets, files, service process or real secrets.
#include "core/recommend/loopback_preview.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <string_view>

namespace {

namespace lb=voxgleam::recommend::loopback;
using lb::ReadState;
using lb::Status;

constexpr std::uint16_t port=49724;
constexpr lb::AcceptedSocket endpoints{
    {lb::Family::ipv4,{127,0,0,1},port},
    {lb::Family::ipv4,{127,0,0,1},50112}
};
// Public, inert repeated bytes for fixture only. Never used by a real listener.
constexpr auto fakeKey=[] {
    std::array<std::uint8_t,lb::keyBytes> key{};
    key.fill(0x62);
    return key;
}();
constexpr std::string_view fakeToken=
    "62626262626262626262626262626262"
    "62626262626262626262626262626262";
constexpr lb::LocalSession enabled{lb::Enable::explicitlyEnabledLocally,port,fakeKey};
constexpr std::string_view proposal=R"({"schemaVersion":1,"params":{"hpfHz":75}})";
constexpr std::string_view noChange=R"({"schemaVersion":1,"params":{"hpfHz":null}})";

int failures=0;
void check(bool condition,std::string_view label) {
    if (condition) return;
    ++failures;
    std::cerr<<label<<'\n'; // Fixed fixture labels, never the incoming request/response.
}

std::string frame(std::string_view body=proposal,std::string_view additional={},
                  std::string_view host="127.0.0.1:49724",std::string_view token=fakeToken) {
    std::string out(lb::requestLine);
    out.append("\r\nHost: ").append(host).append("\r\nAuthorization: Bearer ").append(token)
       .append("\r\nContent-Type: application/json\r\nContent-Length: ")
       .append(std::to_string(body.size())).append("\r\nConnection: close\r\n")
       .append(additional).append("\r\n").append(body);
    return out;
}

std::string replaceOne(std::string value,std::string_view from,std::string_view to) {
    const auto pos=value.find(from);
    check(pos!=std::string_view::npos,"fixture replacement anchor");
    if (pos!=std::string_view::npos) value.replace(pos,from.size(),to);
    return value;
}

void expect(Status status,std::string_view data,std::string_view label,
            lb::LocalSession s=enabled,lb::AcceptedSocket a=endpoints) {
    const auto reply=lb::preview(s,a,data);
    check(reply.status==status,label);
    if (reply.status!=Status::ok)
        check(reply.body.find(fakeToken)==std::string::npos,"no token in errors");
}

} // namespace

int main() {
    const auto good=frame();
    const auto success=lb::preview(enabled,endpoints,good);
    check(success.status==Status::ok,"canonical admitted request");
    check(success.body.find(R"("baseline":"neutral-v1")")!=std::string::npos,"neutral baseline");
    check(success.body.find(R"("projectBound":false,"applied":false)")!=std::string::npos,"preview authority");
    check(success.body.find(R"("parameter":"hpfHz","before":null,"after":75.000000)")!=std::string::npos,
          "real bounded before and after");
    check(success.body.find(fakeToken)==std::string::npos,"no token in success");
    expect(Status::invalidSuggestion,frame(success.body),"report cannot become a new suggestion");
    const auto unchanged=lb::preview(enabled,endpoints,frame(noChange));
    check(unchanged.status==Status::ok && unchanged.body.find(R"("changes":[])")!=std::string::npos,
          "no-op report");

    expect(Status::drop,good,"default off",{});
    auto missing=enabled;
    missing.key={};
    expect(Status::drop,good,"absent key",missing);
    missing.key=std::span(fakeKey).first(31);
    expect(Status::drop,good,"short key",missing);
    constexpr std::array<std::uint8_t,lb::keyBytes> zeroed{};
    missing.key=zeroed;
    expect(Status::drop,frame(proposal,{},"127.0.0.1:49724",std::string(64,'0')),
           "zero key cannot authenticate",missing);
    auto other=endpoints;
    other.peer={lb::Family::ipv4,{127,0,0,2},50112};
    expect(Status::drop,good,"not the exact peer",enabled,other);
    other.peer={lb::Family::ipv6,{127,0,0,1},50112};
    expect(Status::drop,good,"no mapped or IPv6 endpoint",enabled,other);
    other.peer={};
    expect(Status::drop,good,"missing peer metadata",enabled,other);
    other=endpoints;
    other.local.address={};
    expect(Status::drop,good,"not the exact local interface",enabled,other);
    other=endpoints;
    other.local.port=static_cast<std::uint16_t>(port+1);
    expect(Status::drop,good,"not the bound port",enabled,other);
    auto nextSession=enabled;
    std::array<std::uint8_t,lb::keyBytes> rotated=fakeKey;
    ++rotated[31];
    nextSession.key=rotated;
    expect(Status::denied,good,"revoked key does not survive session replacement",nextSession);

    expect(Status::denied,frame(proposal,{},"localhost:49724"),"unapproved host name");
    expect(Status::denied,frame(proposal,{},"rebind.invalid:49724"),"unapproved host suffix");
    expect(Status::denied,frame(proposal,{},"127.0.0.1:49725"),"wrong authority port");
    expect(Status::denied,frame(proposal,{},"127.0.0.1"),"omitted explicit port");
    expect(Status::denied,frame(proposal,{},"127.0.0.1:049724"),"noncanonical port");
    expect(Status::denied,frame(proposal,"Origin: null\r\n"),"null origin");
    expect(Status::denied,frame(proposal,"origin: http://127.0.0.1:49724\r\n"),"same origin");
    expect(Status::denied,frame(proposal,"Origin: https://browser.invalid\r\n"),"foreign origin");
    expect(Status::denied,frame(proposal,"Referer: https://browser.invalid/\r\n"),"referrer");
    expect(Status::denied,frame(proposal,"Sec-Fetch-Site: same-origin\r\n"),"browser metadata");
    expect(Status::denied,frame(proposal,"Forwarded: for=127.0.0.1\r\n"),"forwarding not trusted");
    expect(Status::denied,frame(proposal,"Cookie: fixture=1\r\n"),"no cookie auth");
    expect(Status::denied,frame(proposal,"Transfer-Encoding: chunked\r\n"),"no transfer coding");
    expect(Status::denied,frame(proposal,"Expect: 100-continue\r\n"),"no informational responses");
    expect(Status::malformed,frame(proposal,"hOSt: 127.0.0.1:49724\r\n"),"duplicate host");
    expect(Status::malformed,frame(proposal,"aUtHoRiZaTiOn: Bearer fixture\r\n"),"duplicate auth");
    expect(Status::malformed,frame(proposal,"cOnTeNt-LeNgTh: 1\r\n"),"duplicate length");
    expect(Status::malformed,frame(proposal," x\r\n"),"folding rejected");
    expect(Status::denied,replaceOne(good,"Host: 127.0.0.1:49724\r\n",""),"no Host");
    expect(Status::denied,replaceOne(good,"Authorization: Bearer "+std::string(fakeToken)+"\r\n",""),
           "no Authorization");
    std::string incorrect(fakeToken);
    incorrect.back()='3';
    expect(Status::denied,frame(proposal,{},"127.0.0.1:49724",incorrect),"wrong token");
    incorrect.back()='F';
    expect(Status::denied,frame(proposal,{},"127.0.0.1:49724",incorrect),"noncanonical token");
    expect(Status::denied,frame(proposal,{},"127.0.0.1:49724",fakeToken.substr(1)),"short token");
    expect(Status::malformed,replaceOne(good,"POST ","OPTIONS "),"no preflight");
    expect(Status::malformed,replaceOne(good,"POST ","GET "),"no GET");
    expect(Status::malformed,replaceOne(good,"/v1/suggestion/preview ",
           "http://127.0.0.1:49724/v1/suggestion/preview "),"no absolute request target");
    expect(Status::malformed,replaceOne(good,"preview ","preview?token=fixture "),"no query");
    expect(Status::malformed,replaceOne(good,"application/json","text/plain"),"no simple browser MIME");
    expect(Status::malformed,replaceOne(good,"Content-Length: ","Content-Length: 0"),"canonical length");
    expect(Status::malformed,std::string_view(good).substr(0,good.size()-1),"truncated final body");
    expect(Status::malformed,good+good,"pipelined bytes refused");
    expect(Status::malformed,frame(std::string(3,'`')+"json\n"+std::string(proposal)+"\n"+std::string(3,'`')),"not bare JSON");
    expect(Status::invalidSuggestion,frame(R"({"schemaVersion":2,"params":{"hpfHz":75}})"),"schema version");
    expect(Status::invalidSuggestion,frame(R"({"schemaVersion":1,"params":{"hpfHz":999}})"),"range");
    expect(Status::invalidSuggestion,frame(R"({"schemaVersion":1,"params":{"hpfHz":75,"hpfHz":80}})"),
           "duplicate DSP parameter");
    expect(Status::invalidSuggestion,frame(R"({"schemaVersion":1,"params":{"outputGainDb":6}})"),
           "cannot set output");
    expect(Status::invalidSuggestion,frame(R"({"schemaVersion":1,"params":{"hpfHz":75},"apply":true})"),
           "no apply flag");

    std::string limit(proposal);
    limit.resize(lb::maxBodyBytes,' ');
    expect(Status::ok,frame(limit),"exact JSON body cap");
    limit.push_back(' ');
    expect(Status::tooLarge,frame(limit),"body cap");
    expect(Status::tooLarge,std::string(lb::maxHeaderBytes,'x'),"unterminated header cap");
    expect(Status::tooLarge,frame(proposal,std::string(lb::maxHeaderBytes,'x')+"\r\n"),"header cap");
    expect(Status::tooLarge,std::string(lb::maxFrameBytes+1,'x'),"complete frame cap");

    const auto cut=good.find("\r\n\r\n")+4;
    for (std::size_t n=0;n<good.size();++n) {
        const auto prefix=std::string_view(good).substr(0,n);
        const auto reply=lb::preview(enabled,endpoints,prefix,ReadState::moreMayArrive);
        check(reply.status==Status::awaitBytes && reply.body.empty(),"partial inbound bytes");
        check(reply.bodyBytesNeeded==(n<cut?0:good.size()-n),"exact pending body length");
    }
    check(lb::preview(enabled,endpoints,good,ReadState::moreMayArrive).status==Status::ok,
          "no EOF needed for complete request");
    const auto evilOrigin=frame(proposal,"Origin: null\r\n");
    const auto headersOnly=std::string_view(evilOrigin).substr(0,evilOrigin.find("\r\n\r\n")+4);
    check(lb::preview(enabled,endpoints,headersOnly,ReadState::moreMayArrive).status==Status::denied,
          "unauthorized header not given permission to read a body");

    return failures==0 ? 0 : 1;
}

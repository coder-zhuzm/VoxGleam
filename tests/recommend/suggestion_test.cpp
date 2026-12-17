#include "core/recommend/suggestion.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace voxgleam::recommend::suggestion;
using voxgleam::dsp::Params;
constexpr auto yes=Consent::confirmedLocally;
constexpr auto stopped=Transport::stopped;
constexpr auto validText=R"({"schemaVersion":1,"params":{"hpfHz":80,"comp.ratio":1.5}})";

void expect(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
Target idle() { return {{},stopped,stopped,17}; }
std::string object(std::string_view fields) {
    return R"({"schemaVersion":1,"params":{)"+std::string(fields)+"}}";
}

void grammar() {
    auto target=idle();
    target.params.outputDb=-3.5;
    Review review(target);
    const auto before=target.params;
    const auto reject=[&](std::string_view text) {
        auto result=review.stage(text);
        expect(result.error!=Error::ok && !result.preview,"bad paste accepted");
        expect(target.params==before && target.revision==17,"bad paste modified target");
    };
    for (const auto* text:{
        "", "{}", "[]", "null", R"({"params":{"hpfHz":80}})",
        R"({"schemaVersion":1})", R"({"schemaVersion":1,"params":{}})",
        R"({"schemaVersion":2,"params":{"hpfHz":80}})",
        R"({"schemaVersion":1.0,"params":{"hpfHz":80}})",
        R"({"schemaVersion":1,"schemaVersion":1,"params":{"hpfHz":80}})",
        R"({"params":{"hpfHz":70},"schemaVersion":1,"params":{"hpfHz":80}})",
        R"({"schemaVersion":1,"params":{"hpfHz":80},"confirm":true})",
        R"({"schemaVersion":1,"params":{"hpfHz":80,}})",
        R"({"schemaVersion":1,"params":{"hpfHz":80},})",
        R"({"schemaVersion":1,"params":{"hpfHz":80}/*x*/})"
    }) reject(text);
    for (auto* invalid:{
        "NaN", "-Infinity", "1e999", "1e-999", "true", "null", "[]", "{}", R"("1.5")",
        "1.5,", "+1.2", "01.5", ".5", "1.", "--1", "- 1", "1.00000001", "2 2", "2;echo 1"
    }) reject(object(std::string(R"("comp.ratio":)")+invalid));
    for (auto* field:{
        "outputDb", "path", "token", "plugin", "deviceId", "cmd", "apply",
        "eq[2].db", "eq[0].q ", "Comp.ratio", R"(\u0068pfHz)"
    }) reject(object(std::string(R"("hpfHz":80,")")+field+R"(":1)"));
    reject(object(R"("eq[0].hz":0,"eq[0].db":1)"));
    reject(object(R"("hpfHz":0)"));
    reject(std::string("run this\n")+validText);
    reject(std::string(validText)+"\nrun this");
    reject(std::string(validText)+validText);
    reject(std::string(validText)+std::string(1,'\0'));
    reject(std::string(4096,'['));
    const std::string fence=std::string("```json\r\n")+validText+"\r\n```";
    reject(fence+"\n"+fence);
    reject(fence+" now");
    reject(std::string("```json")+validText+"```");
    expect(review.stage(std::string(4097,' ')).error==Error::tooLarge,"input bound");
    expect(review.stage(object(R"("hpfHz":80,"hpfHz":75)")).error==Error::duplicate,"duplicate key");
    expect(review.stage(object(R"("outputDb":0)")).error==Error::forbidden,"output gain denied");
    expect(review.stage(object(R"("comp.ratio":1)")).error==Error::noChange,"no-op");
    auto result=review.stage(fence);
    expect(result.error==Error::ok && result.preview,"fenced JSON");
    auto after=before;
    after.hpfHz=80; after.comp.ratio=1.5;
    expect(result.preview->before==before && result.preview->after==after,"preserve non-patched fields");
    expect(target.params==before && target.revision==17,"preview has no effect");
    expect(review.apply(result.preview,yes)==Error::ok && target.params==after,"explicit apply");
    const auto off=review.stage(object(R"("hpfHz":null)"));
    expect(off.preview && off.preview->after.hpfHz==0,"explicit HPF off");
}

void limits() {
    auto target=idle();
    Review review(target);
    auto result=review.stage(R"({
       "params":{"hpfHz":110,"eq[0].hz":40,"eq[0].q":0.5,"eq[0].db":-3,
                 "eq[1].hz":16000,"eq[1].q":3,"eq[1].db":3,
                 "comp.thresholdDbfs":-60,"comp.ratio":3,"comp.attackMs":0.1,
                 "comp.releaseMs":2000,"deEss.hz":11000,"deEss.maxReductionDb":4},
       "schemaVersion":1
    })");
    Params expected;
    expected.hpfHz=110;
    expected.eq[0]={40,.5,-3}; expected.eq[1]={16000,3,3};
    expected.comp={-60,3,.1,2000}; expected.deEss={11000,4};
    expect(result.preview && result.preview->after==expected,"all allowed fields at limits");
    for (auto* invalid:{
        R"("hpfHz":44.999999)", R"("hpfHz":110.000001)",
        R"("eq[0].hz":39)", R"("eq[1].hz":16001)",
        R"("eq[0].db":-3.000001)", R"("eq[1].db":3.000001)",
        R"("eq[0].q":0.4999)", R"("eq[1].q":3.01)",
        R"("comp.thresholdDbfs":-61)", R"("comp.thresholdDbfs":1)",
        R"("comp.ratio":0.99)", R"("comp.ratio":3.01)",
        R"("comp.attackMs":0.09)", R"("comp.attackMs":201)",
        R"("comp.releaseMs":4)", R"("comp.releaseMs":2001)",
        R"("deEss.hz":3499)", R"("deEss.hz":11001)",
        R"("deEss.maxReductionDb":-0.01)", R"("deEss.maxReductionDb":4.01)"
    }) expect(review.stage(object(invalid)).error==Error::outOfRange,"DSP range not enforced");
    target.params.outputDb=std::numeric_limits<double>::quiet_NaN();
    expect(review.stage(validText).error==Error::outOfRange,"invalid base");
}

void editGuidance() {
    auto target=idle();
    Review review(target);
    const auto base=target.params;
    struct BadValue { const char* key; const char* invalid; double low,high; };
    for (const BadValue& f:{
        BadValue{"hpfHz","0",45,110}, {"eq[0].hz","39",40,16000}, {"eq[1].hz","16001",40,16000},
        {"eq[0].q","0.499999",.5,3}, {"eq[1].q","4",.5,3}, {"eq[0].db","-4",-3,3},
        {"eq[1].db","3.000001",-3,3}, {"comp.thresholdDbfs","1",-60,0}, {"comp.ratio","4",1,3},
        {"comp.attackMs","0.01",.1,200}, {"comp.releaseMs","2500",5,2000},
        {"deEss.hz","2200",3500,11000}, {"deEss.maxReductionDb","4.1",0,4}
    }) {
        const auto text=std::string("  ```json\r\n")+object(std::string("\"")+f.key+"\":  "+f.invalid+"  ")+"\r\n```\t";
        const auto previous=review.stage(validText).preview;
        const auto result=review.stage(text);
        const auto& problem=result.problem;
        expect(result.error==Error::outOfRange && !result.preview && problem.parameter==f.key &&
               problem.low==f.low && problem.high==f.high && text.substr(problem.offset,problem.length)==f.invalid,
               "wrong parameter hint or numeric selection");
        expect(review.apply(previous,yes)==Error::stale,"invalid edit must disarm the old preview");
    }
    const auto key=[&](std::string_view text,std::string_view marked,Error error) {
        const auto result=review.stage(text);
        const auto& problem=result.problem;
        expect(result.error==error && !result.preview && problem.parameter.empty() &&
               problem.offset==text.rfind(marked) && text.substr(problem.offset,problem.length)==marked,
               "select only the offending key without echoing untrusted content");
    };
    key(object(R"("hpfHz":75, "hpfHz":80)"),R"("hpfHz")",Error::duplicate);
    key(R"({"params":{"hpfHz":80},"schemaVersion":1,"schemaVersion":1})",R"("schemaVersion")",Error::duplicate);
    key(object(R"("comp.ratio":4,"private-tag":0)"),R"("private-tag")",Error::forbidden);
    key(R"({"schemaVersion":1,"params":{"hpfHz":75},"apply":true})",R"("apply")",Error::forbidden);
    key(object(R"("":1)"),R"("")",Error::forbidden);
    const auto inactive=review.stage(object(R"("eq[1].hz":0,"comp.ratio":4)"));
    expect(inactive.problem.parameter=="comp.ratio","inactive EQ shadowed the real error");
    const auto multiple=review.stage(object(R"("deEss.hz":2400,"eq[0].q":4)"));
    expect(multiple.problem.parameter=="deEss.hz","highlight first invalid input, not first schema field");
    expect(!review.stage("bad").problem.length && !review.stage(validText).problem.length &&
           !review.stage(std::string(4097,'x')).problem.length,"stale diagnostics");
    expect(target.params==base && target.revision==17,"guidance changed draft");
}

void fixedDecimalAndInactiveEqGuidance() {
    auto target=idle();
    target.params.eq[0].hz=0;
    Review review(target);
    const auto base=target.params;
    const auto check=[&](const std::string& text,Error error,Hint hint,const char* field,const char* marked) {
        const auto old=review.stage(validText).preview;
        const auto result=review.stage(text);
        const auto& issue=result.problem;
        expect(result.error==error && !result.preview && issue.hint==hint &&
               issue.parameter==field && text.substr(issue.offset,issue.length)==marked,
               "actionable diagnostic must mark the right known field or value");
        expect(old && review.apply(old,yes)==Error::stale && target.revision==17 && target.params==base,
               "diagnostics must not stage, apply, or leave old Apply armed");
    };
    check(object(R"("comp.ratio":"1.5")"),Error::syntax,Hint::decimal,"comp.ratio",R"("comp.ratio")");
    check(object(R"("eq[1].hz":3e3)"),Error::syntax,Hint::decimal,"eq[1].hz",R"("eq[1].hz")");
    check(object(R"("comp.attackMs":1E2)"),Error::syntax,Hint::decimal,"comp.attackMs",R"("comp.attackMs")");
    check(object(R"("comp.ratio":1.0000001)"),Error::syntax,Hint::decimal,"comp.ratio",R"("comp.ratio")");
    check(object(R"("hpfHz":true)"),Error::syntax,Hint::decimal,"hpfHz",R"("hpfHz")");
    check(object(R"("eq[0].db":1.5)"),Error::outOfRange,Hint::eqNeedsFrequency,"eq[0].db","1.5");
    check(object(R"("eq[1].hz":0,"eq[1].db":-2)"),Error::outOfRange,Hint::eqNeedsFrequency,"eq[1].hz","0");
    check(object(R"("eq[1].db":1,"eq[1].hz":0)"),Error::outOfRange,Hint::eqNeedsFrequency,"eq[1].db","1");
    check(object(R"("eq[0].db":5)"),Error::outOfRange,Hint::none,"eq[0].db","5");
    check(object(R"("eq[1].hz":35)"),Error::outOfRange,Hint::none,"eq[1].hz","35");
    expect(review.stage(R"({"schemaVersion":1 "params":{}})").problem.hint==Hint::none,
           "generic JSON punctuation errors must not masquerade as a decimal error");
    const auto enabled=review.stage(object(R"("eq[0].db":1.5,"eq[0].hz":1200)"));
    expect(enabled.preview && enabled.preview->after.eq[0].hz==1200 &&
           enabled.preview->after.eq[0].db==1.5 && target.params==base && target.revision==17,
           "correction may preview but not apply a previously disabled EQ");
    const auto off=review.stage(object(R"("eq[1].hz":0,"eq[1].db":0)"));
    expect(off.preview && off.preview->after.eq[1].hz==0 && off.preview->after.eq[1].db==0 &&
           target.params==base && target.revision==17,"legitimate dormant band still stages");
}

void transportLocks() {
    using T=Transport;
    Target unknown;
    Review defaults(unknown);
    expect(defaults.stage(validText).error==Error::locked,"unknown must fail closed");
    for (auto record:{T::unknown,T::stopped,T::active}) for (auto stream:{T::unknown,T::stopped,T::active}) {
        if (record==stopped && stream==stopped) continue;
        auto target=idle();
        Review review(target);
        const auto a=review.stage(validText).preview;
        target.recording=record; target.streaming=stream;
        expect(review.apply(a,yes)==Error::locked && target.params==Params{},"unsafe apply");
        target.recording=target.streaming=stopped;
        expect(review.apply(a,yes)==Error::stale,"blocked apply replay");
        const auto b=review.stage(validText).preview;
        expect(review.apply(b,yes)==Error::ok,"setup accepted");
        target.recording=record; target.streaming=stream;
        expect(review.undo(b,yes)==Error::locked,"unsafe undo");
        expect(review.stage(validText).error==Error::locked,"unsafe stage");
        expect(target.params==b->after && target.revision==18,"locked writes changed target");
    }
}

void reviewFlow() {
    auto target=idle();
    Review review(target);
    const auto stage=[&]{return review.stage(validText).preview;};
    expect(review.apply({},yes)==Error::stale,"empty ticket");
    auto a=stage();
    expect(review.apply(a,Consent::none)==Error::notConfirmed,"missing consent");
    expect(review.apply(a,yes)==Error::stale,"replay decline");
    a=stage(); review.cancel();
    expect(review.apply(a,yes)==Error::stale,"cancel");
    a=stage();
    expect(review.stage("bad").error!=Error::ok && review.apply(a,yes)==Error::stale,"bad replacement");
    a=stage(); auto b=stage();
    expect(review.apply(a,yes)==Error::stale,"old button");
    Review other(target);
    expect(review.apply(other.stage(validText).preview,yes)==Error::stale,"foreign ticket");
    ++target.revision;
    expect(review.apply(b,yes)==Error::stale,"project changed");
    a=stage(); target.params.outputDb=-4;
    expect(review.apply(a,yes)==Error::stale,"manual edit");
    b=stage();
    expect(review.apply(b,yes)==Error::ok && review.apply(b,yes)==Error::stale,"single use");
    expect(review.undo(b,Consent::none)==Error::notConfirmed,"undo without consent");
    target.params.deEss.maxReductionDb=1;
    expect(review.undo(b,yes)==Error::stale && target.params.deEss.maxReductionDb==1,"undo over edit");
    target.params=b->after;
    ++target.revision;
    expect(review.undo(b,yes)==Error::stale,"undo over later revision");
    target=idle();
    target.revision=(std::numeric_limits<std::uint64_t>::max)()-1;
    expect(review.apply(stage(),yes)==Error::exhausted && target.params==Params{},"revision wrap");
}

void audition() {
    // Real DSP on disposable copies: preview never touches the editor target.
    auto target=idle();
    Review review(target);
    const auto result=review.stage(object(R"("eq[0].hz":2000,"eq[0].db":-3)"));
    expect(result.preview && target.params==Params{},"preview setup");
    for (unsigned rate:{44100u,48000u}) {
        std::vector<float> dry(rate);
        for (unsigned i=0;i<rate;++i)
            dry[i]=static_cast<float>(.1*std::sin(2*std::numbers::pi*2000*i/rate));
        const auto render=[&](const Params& p) {
            voxgleam::dsp::Chain chain;
            expect(chain.prepare(rate,p),"prepare DSP");
            auto copy=dry;
            chain.process(copy.data(),copy.size());
            return copy;
        };
        const auto after=render(result.preview->after);
        expect(render(target.params)==dry,"preview changed current output");
        double pre=0,post=0;
        for (unsigned i=rate/2;i<rate;++i) {
            pre+=dry[i]*dry[i]; post+=after[i]*after[i];
        }
        expect(std::abs(10*std::log10(post/pre)+3)<.01,"preview EQ response");
    }
    expect(review.apply(result.preview,yes)==Error::ok && target.params==result.preview->after,"described state");
    expect(review.undo(result.preview,yes)==Error::ok && target.params==Params{},"restore");
    expect(review.undo(result.preview,yes)==Error::stale && target.revision==19,"undo once");
}
}

int main() try {
    grammar(); limits(); editGuidance(); fixedDecimalAndInactiveEqGuidance(); transportLocks(); reviewFlow(); audition();
    std::puts("PASS local suggestions: grammar, DSP bounds, decimal/disabled-EQ hints, 8 transport locks, review/undo, 44.1/48 kHz");
    return 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr,"FAIL: %s\n",ex.what());
    return 1;
}

// SPDX-License-Identifier: MIT
// Direct standalone test. No filesystem, source audio, chooser, or devices.
#include "core/recording/paired_take_receipt.hpp"
#include <cstdlib>
#include <iostream>

namespace r=voxgleam::recording::paired_take_receipt;
namespace {
unsigned checks;
void check(bool ok,const char* description) {
    if(!ok) {std::cerr<<"FAIL "<<description<<'\n';std::exit(1);}
    ++checks;
}
template<std::size_t N> std::array<std::uint8_t,N> seq(unsigned begin) {
    std::array<std::uint8_t,N> b{};
    for(std::size_t i=0;i<N;++i) b[i]=static_cast<std::uint8_t>(begin+i);
    return b;
}
std::string hex(std::span<const std::uint8_t> bytes) {
    constexpr char digits[]="0123456789abcdef";
    std::string result;
    for(const auto x:bytes) {result+=digits[x>>4];result+=digits[x&15];}
    return result;
}
void reseal(r::Encoded& changed) { // simulate a valid-checksum untrusted sidecar
    const auto h=r::detail::checksum(std::span<const std::uint8_t>(changed).first(r::payloadBytes));
    check(bool(h),"fixture checksum");
    std::copy(h->begin(),h->end(),changed.begin()+r::payloadBytes);
}
}

int main() {
    const r::Fields source{seq<16>(1),seq<16>(33),0x0102030405060708ull,48000,700,48000*180+1,
        seq<32>(65),seq<32>(129)};
    const auto encoded=r::encode(source);
    check(encoded && r::encode(source)==encoded,"repeatable fixed-size encoding");
    // Independent Python struct + hashlib golden bytes, not a self-roundtrip.
    constexpr std::string_view golden=
        "5647505245435631010000000102030405060708090a0b0c0d0e0f102122232425262728292a2b2c2d2e2f30"
        "080706050403020180bb0000bc0200000000000001d6830000000000"
        "4142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f60"
        "8182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0"
        "6446e3e44aa550b1e09918f0cc5d64e02768911053bcb024f0b078423dd959c3";
    check(hex(*encoded)==golden && r::encodedBytes==168,"stable LE layout and checksum");
    const auto parsed=r::parse(*encoded);
    check(parsed.error==r::Error::none && parsed.claim && parsed.claim->fields==source,
          "exact claim above review cap");
    const auto invalid=[](auto bytes,r::Error expected,const char* what) {
        auto p=r::parse(bytes);
        check(p.error==expected && !p.claim,what);
    };
    for(std::size_t len=0;len<encoded->size();++len) {
        invalid(std::span<const std::uint8_t>(*encoded).first(len),r::Error::size,"all truncations");
    }
    std::array<std::uint8_t,r::encodedBytes+1> extra{};
    std::copy(encoded->begin(),encoded->end(),extra.begin());
    invalid(extra,r::Error::size,"trailing bytes forbidden");
    auto bad=*encoded;
    bad[8]=2;reseal(bad);
    invalid(bad,r::Error::version,"unknown checksum-consistent format version rejected");
    bad=*encoded;
    bad[0]='X';reseal(bad);
    invalid(bad,r::Error::magic,"unrelated format rejected");
    for(std::size_t at=12;at<encoded->size();++at) {
        bad=*encoded;bad[at]^=1;
        invalid(bad,r::Error::checksum,"data or checksum bit flip rejected");
    }
    // Even a verified checksum must not admit impossible metadata fields.
    for(auto [offset,count]:std::array<std::array<unsigned,2>,7>{{
        {12,16},{28,16},{44,8},{52,4},{64,8},{72,32},{104,32}
    }}) {
        bad=*encoded;std::fill_n(bad.begin()+offset,count,0);reseal(bad);
        invalid(bad,r::Error::fields,"zero keys/incarnation/rate/span/digest rejected");
    }
    bad=*encoded;std::fill_n(bad.begin()+56,8,255);reseal(bad);
    invalid(bad,r::Error::fields,"first+frames overflow rejected");
    bad=*encoded;std::fill_n(bad.begin()+64,8,255);reseal(bad);
    invalid(bad,r::Error::fields,"count beyond paired WAV size rejected");

    auto maximum=source;
    maximum.rate=44100;maximum.frames=r::maxFrames;
    maximum.firstFrame=std::numeric_limits<std::uint64_t>::max()-maximum.frames;
    const auto limit=r::encode(maximum);
    const auto parsedLimit=limit?r::parse(*limit):r::Parsed{};
    check(parsedLimit.claim && parsedLimit.claim->fields==maximum,"max RIFF frames and uint64 end accepted");
    ++maximum.firstFrame;
    check(!r::encode(maximum),"publisher fields reject frame arithmetic overflow");
    maximum.firstFrame=0;++maximum.frames;
    check(!r::encode(maximum),"publisher fields reject excess paired RIFF frames");

    auto distinct=source;distinct.take[0]^=17;
    const auto alternate=r::encode(distinct);
    const auto p2=alternate?r::parse(*alternate):r::Parsed{};
    check(alternate && *alternate!=*encoded && p2.claim &&
          p2.claim->fields.rawPcm==parsed.claim->fields.rawPcm &&
          p2.claim->fields.wetPcm==parsed.claim->fields.wetPcm &&
          p2.claim->fields.take!=parsed.claim->fields.take,
          "bit-identical signal preserves distinct writer-issued take IDs");
    auto swapped=source;std::swap(swapped.rawPcm,swapped.wetPcm);
    const auto swappedBytes=r::encode(swapped);
    const auto parsedSwapped=swappedBytes?r::parse(*swappedBytes):r::Parsed{};
    check(swappedBytes && *swappedBytes!=*encoded && parsedSwapped.claim && parsedSwapped.claim->fields==swapped,
          "RAW and Wet roles not normalized or sorted");

    const auto h=hex(source.rawPcm);
    check(r::decodeWriterDigest(h)==source.rawPcm &&
          !r::decodeWriterDigest(h.substr(0,63)) && !r::decodeWriterDigest(h+"0") &&
          !r::decodeWriterDigest(std::string(64,'0')) &&
          !r::decodeWriterDigest("G"+h.substr(1)) && !r::decodeWriterDigest("A"+h.substr(1)),
          "canonical computed writer digest conversion without audio authority");
    std::cout<<"paired receipt fixture: "<<checks<<" checks passed\n";
}

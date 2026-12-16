#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace voxgleam::recording::recovery {
// Streaming FIPS 180-4 SHA-256. State lives on the disk consumer, never on
// the real-time producer. digest() seals a copy, leaving the live hash intact.
class Sha256 {
public:
    void update(std::span<const char> bytes) {
        total_+=bytes.size();
        while (!bytes.empty()) {
            auto n=std::min(bytes.size(), data_.size()-used_);
            std::memcpy(data_.data()+used_,bytes.data(),n);
            used_+=n; bytes=bytes.subspan(n);
            if (used_==data_.size()) { transform(); used_=0; }
        }
    }
    std::string digest() const {
        Sha256 copy=*this;
        std::array<char,128> padding{};
        padding[0]=static_cast<char>(0x80);
        const auto n=copy.used_<56?56-copy.used_:120-copy.used_;
        const auto bits=total_*8;
        for (unsigned i=0;i<8;++i) padding[n+i]=static_cast<char>(bits>>(56-8*i));
        copy.update(std::span<const char>(padding.data(),n+8));
        std::string out;
        constexpr char hex[]="0123456789abcdef";
        out.reserve(64);
        for (auto w:copy.state_)
            for (int shift=28;shift>=0;shift-=4) out.push_back(hex[(w>>shift)&15u]);
        return out;
    }
private:
    void transform() {
        constexpr std::array<std::uint32_t,64> k{
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
        std::array<std::uint32_t,64> w{};
        for (unsigned i=0;i<16;++i) {
            for(unsigned j=0;j<4;++j) w[i]=(w[i]<<8)|data_[4*i+j];
        }
        for(unsigned i=16;i<64;++i) {
            const auto a=w[i-15], b=w[i-2];
            w[i]=w[i-16]+(std::rotr(a,7)^std::rotr(a,18)^(a>>3))+w[i-7]
                +(std::rotr(b,17)^std::rotr(b,19)^(b>>10));
        }
        auto a=state_[0],b=state_[1],c=state_[2],d=state_[3];
        auto e=state_[4],f=state_[5],g=state_[6],h=state_[7];
        for(unsigned i=0;i<64;++i) {
            const auto x=h+(std::rotr(e,6)^std::rotr(e,11)^std::rotr(e,25))
                +((e&f)^((~e)&g))+k[i]+w[i];
            const auto y=(std::rotr(a,2)^std::rotr(a,13)^std::rotr(a,22))+((a&b)^(a&c)^(b&c));
            h=g;g=f;f=e;e=d+x;d=c;c=b;b=a;a=x+y;
        }
        state_[0]+=a;state_[1]+=b;state_[2]+=c;state_[3]+=d;
        state_[4]+=e;state_[5]+=f;state_[6]+=g;state_[7]+=h;
    }

    std::array<std::uint32_t,8> state_{0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                                       0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    std::array<unsigned char,64> data_{};
    std::uint64_t total_{};
    std::size_t used_{};
};
}

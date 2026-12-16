#include "core/playback/aligned_player.hpp"
#include <array>
#include <cmath>
#include <stdexcept>
#include <iostream>
#include <limits>
using voxgleam::playback::AlignedPlayer;
using voxgleam::playback::Clip;

void require(bool ok,const char* msg) { if(!ok) throw std::runtime_error(msg); }
int main() {
 constexpr std::size_t n=2000;
 std::array<float,n> a{}, b{}, c{}, l{},r{};
 for(std::size_t i=0;i<n;++i) {
   const float x=static_cast<float>(i)/float(n)*.5f;
   a[i]=b[i]=x; c[i]=-x;
 }
 Clip tracks[]={{a.data(),n},{b.data(),n},{c.data(),n}};
 AlignedPlayer p; float* out[]={l.data(),r.data()};
 require(p.prepare(tracks,3,48000),"prepare");
 require(!p.select(3)&&!p.seek(n+1),"bounds");
 p.render(out,2,10);
 require(p.position()==0 && l[5]==0,"initially silent");
 p.setPlaying(true); p.render(out,2,300);
 require(p.position()==300 && l[198]==a[198] && l==r,"aligned mono duplication");
 require(p.select(1),"select same waveform");
 p.render(out,2,500);
 for(std::size_t i=0;i<500;++i) require(std::abs(l[i]-a[300+i])<1e-6,"same waveform switch discontinuity");
 p.setLooping(true); require(p.seek(n-20),"near end seek");
 p.render(out,2,60);
 require(p.position()==40 && l[18]==a[n-2] && l[20]==a[0] && l[59]==a[39],"shared loop position");
 require(p.select(2),"select new lane"); p.render(out,2,37);
 require(l[0]>0&& std::abs(l[36])<=std::abs(a[76])+1e-6,"fade starts smoothly");
 require(p.select(0),"interrupt fade"); p.render(out,2,500);
 require(std::abs(l[499]-a[576])<1e-6,"rapid reselect settles at correct frame");
 p.setPlaying(false); p.render(out,2,20);
 require(p.position()==577 && l[0]==0,"pause preserves location");
 p.setLooping(false); require(p.seek(n-3),"seek eof");
 p.setPlaying(true); p.render(out,2,8);
 require(l[2]==a[n-1]&&l[3]==0&&p.position()==n&&!p.isPlaying(),"EOF stop");
 p.setPlaying(true); p.render(out,2,7);
 require(p.position()==7&&l[5]==a[5],"restart after EOF");
 p.setGain(0); p.setLooping(true); p.render(out,2,1500);
 require(std::abs(l[1499])<1e-6,"volume reaches zero");
 Clip invalid[]={{a.data(),n},{b.data(),n-1}};
 require(!p.prepare(invalid,2,48000),"mismatched frame count");
 a[0]=std::numeric_limits<float>::quiet_NaN();
 require(p.prepare(tracks,3,44100),"reprepare");
 p.setPlaying(true); p.render(out,2,1);
 require(l[0]==0&&r[0]==0,"invalid sample stays silent");
 std::cout<<"PASS: exact shared cursor, identical-lane fade, interrupt, loop/seek, EOF, mute, bounds and nonfinite protection\n";
}

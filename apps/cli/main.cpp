
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
namespace fs = std::filesystem;
struct Invalid : std::runtime_error { using std::runtime_error::runtime_error; };
using Bytes = std::vector<unsigned char>;
uint32_t u32(const Bytes& b, size_t p) {
 return uint32_t(b[p]) | uint32_t(b[p+1])<<8 | uint32_t(b[p+2])<<16 | uint32_t(b[p+3])<<24;
}
uint32_t u16(const Bytes& b, size_t p) { return b[p] | uint32_t(b[p+1])<<8; }
bool tag(const Bytes& b,size_t p,const std::string& s) {
 return p+4<=b.size() && std::equal(s.begin(),s.end(),b.begin()+p);
}
struct Wav { unsigned rate; unsigned bits; unsigned format; std::vector<float> samples; };
Wav read_wav(const fs::path& path) {
 const auto size=fs::file_size(path);
 if(size<44 || size>64u*1024*1024) throw Invalid("WAV size out of range");
 Bytes b(size);
 std::ifstream f(path,std::ios::binary);
 if(!f.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(size))) throw Invalid("unreadable input");
 if(!tag(b,0,"RIFF") || !tag(b,8,"WAVE") || u32(b,4)+uint64_t(8)!=size) throw Invalid("invalid RIFF/WAVE");
 size_t fmt=0,data=0,data_size=0;
 for(size_t p=12;p<b.size();) {
   if(b.size()-p<8) throw Invalid("truncated chunk header");
   const auto n=static_cast<size_t>(u32(b,p+4));
   if(n+(n&1)>b.size()-p-8) throw Invalid("truncated chunk");
   if(tag(b,p,"fmt ")) { if(fmt||n<16) throw Invalid("invalid fmt chunk"); fmt=p+8; }
   if(tag(b,p,"data")) { if(data) throw Invalid("duplicate data"); data=p+8; data_size=n; }
   p+=8+n+(n&1);
 }
 if(!fmt||!data||!data_size) throw Invalid("missing fmt or audio data");
 const unsigned format=u16(b,fmt), ch=u16(b,fmt+2), rate=u32(b,fmt+4), bits=u16(b,fmt+14), stride=bits/8;
 if(ch!=1 || (rate!=44100 && rate!=48000)) throw Invalid("expected mono 44.1/48 kHz; select channel before import");
 if(!((format==1&&(bits==16||bits==24))||(format==3&&bits==32)) ||
    u16(b,fmt+12)!=stride || u32(b,fmt+8)!=rate*stride || data_size%stride)
    throw Invalid("expected canonical PCM16/24 or IEEE float32 WAV");
 Wav w{rate,bits,format,{}}; w.samples.reserve(data_size/stride);
 for(size_t i=data;i<data+data_size;i+=stride) {
   float value{};
   if(format==3) value=std::bit_cast<float>(u32(b,i));
   else {
    const uint32_t raw=bits==16?u16(b,i):u16(b,i)|(uint32_t(b[i+2])<<16);
    const auto sign=uint32_t(1)<<(bits-1);
    const int32_t signed_raw=raw&sign?int32_t(raw)-int32_t(sign*2):int32_t(raw);
    value=static_cast<float>(signed_raw)/sign;
   }
   if(!std::isfinite(value)) throw Invalid("non-finite sample");
   w.samples.push_back(value);
 }
 return w;
}
void integer(std::ostream& f,uint32_t n,int bytes) {
 for(int i=0;i<bytes;++i) f.put(static_cast<char>((n>>(8*i))&255));
}
void write_wav(const fs::path& p,unsigned rate,const std::vector<float>& x) {
 std::ofstream f(p,std::ios::binary); f.exceptions(std::ios::failbit|std::ios::badbit);
 const auto n=static_cast<uint32_t>(x.size()*4);
 f.write("RIFF",4); integer(f,48+n,4); f.write("WAVEfmt ",8); integer(f,16,4);
 integer(f,3,2); integer(f,1,2); integer(f,rate,4); integer(f,rate*4,4); integer(f,4,2); integer(f,32,2);
 f.write("fact",4); integer(f,4,4); integer(f,static_cast<uint32_t>(x.size()),4);
 f.write("data",4); integer(f,n,4);
 for(float v:x) integer(f,std::bit_cast<uint32_t>(v),4);
 f.close();
}
#include "voxgleam/peak_eq.hpp"
double peak(const std::vector<float>& x) {
 double p=0; for(float v:x) p=std::max(p,std::abs(double(v))); return p;
}
#include "production.hpp"
int main(int argc,char** argv) {
 try {
  if(argc>1&&offline::command(argv[1])) return offline::run(argc,argv);
  if(argc!=5||std::string(argv[1])!="--input"||std::string(argv[3])!="--out")
   throw Invalid("usage: voxgleam --input take.wav --out new-session-directory");
  const fs::path out(argv[4]);
  if(!fs::is_regular_file(argv[2])) throw Invalid("input is not a regular file");
  const auto w=read_wav(argv[2]);
  if(!fs::create_directory(out)) throw Invalid("output session already exists; no files overwritten");
  try {
   auto y=w.samples; PeakEQ eq(w.rate); for(float& v:y) { v=eq(v); if(!std::isfinite(v)) throw Invalid("non-finite EQ output"); }
   write_wav(out/"dry.wav",w.rate,w.samples); write_wav(out/"eq.wav",w.rate,y);
   std::ofstream report(out/"report.json"); report.exceptions(std::ios::failbit|std::ios::badbit);
   report.imbue(std::locale::classic());
   report << std::setprecision(12) << "{\n  \"schemaVersion\": 1,\n  \"stage\": \"VG-01\",\n"
    << "  \"input\": {\"channels\": 1, \"sampleRateHz\": " << w.rate
    << ", \"sampleCount\": " << w.samples.size() << ", \"inputBits\": " << w.bits << "},\n"
    << "  \"original\": {\"file\": \"dry.wav\", \"samplePeakLinear\": " << peak(w.samples) << "},\n"
    << "  \"candidates\": [{\"id\": \"fixed-eq\", \"file\": \"eq.wav\", \"samplePeakLinear\": "
    << peak(y) << ", \"parameters\": {\"eq.frequencyHz\": 2800, \"eq.gainDb\": 3, \"eq.q\": 1}}]\n}\n";
   report.close();
  } catch(...) {
   // Only remove paths created by this run, never user inputs or prior sessions.
   std::error_code ec;
   fs::remove(out/"dry.wav",ec); fs::remove(out/"eq.wav",ec); fs::remove(out/"report.json",ec); fs::remove(out,ec);
   throw;
  }
  return 0;
 } catch(const Invalid& e) { std::cerr << e.what() << '\n'; return 2; }
   catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 4; }
}

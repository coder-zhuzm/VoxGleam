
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
#include "../../core/use_case/wav.hpp"
namespace fs=std::filesystem;
using voxgleam::app::detail::Invalid;
using voxgleam::app::detail::read_wav;
using voxgleam::app::detail::write_wav;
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

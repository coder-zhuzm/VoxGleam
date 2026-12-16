#include "core/use_case/export_choice.hpp"
#include <iostream>
#include <fstream>
#include <stdexcept>
#include <chrono>
using namespace voxgleam;
namespace fs=std::filesystem;
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
struct Scratch {
 fs::path p=fs::temp_directory_path()/("vg-export-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 Scratch(){if(!fs::create_directory(p))throw std::runtime_error("temp exists");}
 ~Scratch(){std::error_code ec;fs::remove_all(p,ec);}
};
int main(){
 Scratch s;
 const auto in=s.p/"source.wav";
 std::vector<float> samples(48000*2);
 for(std::size_t i=0;i<samples.size();++i) samples[i]=.8f*std::sin(2.*3.141592653589793*2800.*i/48000.);
 app::detail::write_wav(in,48000,samples);
 auto rev=app::inspectWav(in).revision;
 app::ChoiceExport e{in,s.p/"fx",{110,48000},std::nullopt,rev,"clear",{}};
 e.preset.eq[0]={2800,1,3};
 const auto exported=app::exportChoice(e);
 if(exported.status!=app::Status::success)throw std::runtime_error(exported.message);
 auto produced=app::detail::read_wav(e.output/"selected.wav");
 require(produced.samples.size()==48000 && fs::exists(e.output/"preset-clear.json"),"chosen output");
 analysis::Meter m;
 auto levels=m.measure(produced.samples,48000);
 require(levels.truePeakDbtp<=-1.0 && levels.truePeakDbtp>=-1.5,"separate safety attenuation");
 auto params=app::detail::load(e.output/"preset-clear.json");
 require(params.find("\"db\":3")!=std::string::npos && params.find("\"outputDb\":0")!=std::string::npos,"preset unmodified");
 require(app::exportChoice(e).status==app::Status::invalid,"no overwrite");
 require(app::inspectWav(in).revision==rev && app::detail::read_wav(in).samples==samples,"source unchanged");
 auto bad=e; bad.output=s.p/"bad"; bad.choiceId="none";
 require(app::exportChoice(bad).status==app::Status::invalid&&!fs::exists(bad.output),"no preference means no export");
 bad=e; bad.output=s.p/"old"; bad.expectedRevision->fileBytes+=4;
 require(app::exportChoice(bad).status==app::Status::invalid&&!fs::exists(bad.output),"source version");
 bad=e; bad.output=s.p/"cancel"; std::stop_source stop; stop.request_stop();
 require(app::exportChoice(bad,stop.get_token()).status==app::Status::cancelled&&!fs::exists(bad.output),"cancel preserved");
 bad=e; bad.output=s.p/"original";bad.choiceId="dry";
 require(app::exportChoice(bad).status==app::Status::success&&!fs::exists(bad.output/"preset-dry.json"),"original no preset");
 require(app::detail::read_wav(bad.output/"selected.wav").samples.front()==samples[110],"dry sample selection preserved");
 std::cout<<"PASS: original range render, reusable gain unaffected by export attenuation, peaks checked, canceled/stale/no preference/no overwrite\n";
}

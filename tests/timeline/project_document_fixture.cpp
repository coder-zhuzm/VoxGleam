#include "core/timeline/project_document.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
namespace t=voxgleam::timeline;
namespace d=t::document;
using E=d::Error;
namespace {
int checks{};
void check(bool yes,const char* label) {
    if(!yes){std::cerr<<"FAIL "<<label<<'\n';std::exit(1);}++checks;
}
template<std::size_t N> std::array<std::uint8_t,N> pattern(unsigned seed) {
    std::array<std::uint8_t,N> x{};for(std::size_t i=0;i<N;++i)x[i]=static_cast<std::uint8_t>(seed+11*i);return x;
}
void fixChecksum(d::Bytes& bytes) {
    const auto n=bytes.size()-64;
    const auto sum=d::wire::checksum(std::span(bytes).first(n));
    std::copy(sum.begin(),sum.end(),bytes.begin()+static_cast<std::ptrdiff_t>(n));
}
void put64(d::Bytes& bytes,std::size_t at,std::uint64_t v) {
    for(unsigned i=0;i<8;++i) bytes.at(at+i)=static_cast<std::uint8_t>(v>>(i*8));
}
}
int main(int argc,char** argv) {
    // Caller provides an exclusively created disposable test directory.
    if(argc!=2 || !std::filesystem::is_empty(argv[1])){std::cerr<<"need empty private test directory\n";return 2;}
    const d::Key project=pattern<16>(1);
    const t::Frame origin=(t::Frame{1}<<40)+100;
    const d::Binding a{pattern<16>(3),27,pattern<32>(19),pattern<32>(20),{11,83,48000,origin,30}},
                     b{pattern<16>(4),28,pattern<32>(23),pattern<32>(24),{18,84,48000,7,40}};
    const std::array live{a,b};
    const std::array stamps{a.current,b.current};
    const std::array initial{t::Clip{9000,a.current,{4,28},2},t::Clip{3,b.current,{12,22},35}};
    auto editor=t::Editor::create(48000,initial,stamps);check(editor.has_value(),"setup");
    check(editor->split(1,9000,11,stamps)==t::Status::ok,"split");
    check(editor->trim(2,9001,{15,23},stamps)==t::Status::ok,"trim creates independent interior gap");
    const auto saved=d::save(project,*editor,3,live);check(saved.error==E::none,"save");
    // A separately coded golden header, declarative little-endian numbers.
    constexpr std::array<std::uint8_t,12> head{'V','G','L','I','N','K','E','D',1,0,0,0};
    check(std::ranges::equal(head,std::span(saved.bytes).first(12)),"version magic");
    check(saved.bytes[28]==0x80 && saved.bytes[29]==0xbb && saved.bytes[30]==0 && saved.bytes[31]==0 &&
          saved.bytes[32]==3 && saved.bytes[33]==0 && saved.bytes.size()==36+3*136+64,"wire widths");
    check(saved.bytes==d::save(project,*editor,3,live).bytes,"same snapshot -> same bytes");
    const auto path=std::filesystem::path(argv[1])/"cuts.vgedits";
    {std::ofstream o(path,std::ios::binary);check(d::writeToUnpublishedStage(saved,o),"staging write");
       o.close();check(!!o,"real sidecar written");}
    std::ifstream input(path,std::ios::binary);
    const d::Bytes disk{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    check(disk==saved.bytes,"closed and reopened file unchanged");
    const auto refuse=[&](const auto& bytes,const auto& catalog,E expected,const char* label){
        const auto result=d::load(project,bytes,catalog);check(result.error==expected&&!result.editor,label);
    };
    std::string fileText(reinterpret_cast<const char*>(disk.data()),disk.size());
    std::istringstream strict(fileText);strict.exceptions(std::ios::eofbit|std::ios::badbit|std::ios::failbit);
    check(d::loadFile(project,strict,live).editor.has_value(),"exact complete envelope under strict stream exceptions");
    for(int variant=0;variant<3;++variant){
        auto invalid=fileText;
        if(variant==0) invalid.push_back('x');
        if(variant==1) invalid.pop_back();
        if(variant==2) invalid[33]=char(0xff);
        std::istringstream reader(invalid);
        const auto rejected=d::loadFile(project,reader,live);
        check(!rejected.editor&&rejected.error==(variant==2?E::limit:E::badFormat),"bounded reader rejects malformed envelope");
        if(variant==2) check(reader.tellg()==std::streampos(36),"oversized count reads header only");
    }
    std::ostringstream failedStage;failedStage.setstate(std::ios::badbit);
    check(!d::writeToUnpublishedStage(saved,failedStage),"reject failed staging output");
    std::ostringstream untouched;check(!d::writeToUnpublishedStage(d::Saved{E::limit,{}},untouched)&&
           untouched.str().empty(),"invalid save writes zero bytes");
    // New session issues fresh ephemeral take+revision stamps in opposite order.
    auto reopened=live;reopened[0].current.take=300;reopened[0].current.revision=111;
    reopened[1].current.take=100;reopened[1].current.revision=112;std::swap(reopened[0],reopened[1]);
    const std::array now{reopened[0].current,reopened[1].current};
    std::ifstream reopenedFile(path,std::ios::binary);
    auto loaded=d::loadFile(project,reopenedFile,reopened);
    check(loaded.error==E::none&&loaded.editor&&loaded.editor->undoDepth()==0&&loaded.editor->revision()==1,
          "fresh editor, no live token restoration");
    check(loaded.editor->clips().size()==3 && loaded.editor->clips()[0].source.take==300 &&
          loaded.editor->clips()[2].source.take==100,"clip/source order not substituted by catalog order");
    constexpr int expected[]{-1,-1,4,5,6,7,8,9,10,11,12,-1,-1,-1,-1,17,18,19,20,21,22,23,24,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,12,13,14,15,16,17,18,19,20,21,-1};
    for(std::size_t i=0;i<std::size(expected);++i) {
        const auto point=loaded.editor->locate(i,now);
        if(expected[i]<0) check(!point,"gap or end stays silent");
        else check(point&&point->relativeFrame==static_cast<t::Frame>(expected[i])&&
                   point->absoluteFrame==(i<35?origin:7)+static_cast<t::Frame>(expected[i]),"exact mapped frame");
    }
    check(d::save(project,*loaded.editor,1,reopened).bytes==disk,"canonical round-trip with new source stamps");
    auto invalidSave=[&](const auto& projectKey,t::Id rev,const auto& cat,E expectedError){
        const auto s=d::save(projectKey,*editor,rev,cat);check(s.error==expectedError&&s.bytes.empty(),"invalid save no partial bytes");
    };
    invalidSave(project,2,live,E::staleEdit);invalidSave(d::Key{},3,live,E::invalidProject);
    invalidSave(project,3,reopened,E::changedSource);
    check(d::load(d::Key{},disk,reopened).error==E::invalidProject &&
          d::load(pattern<16>(2),disk,reopened).error==E::wrongProject,"reject cross-project");
    refuse(disk,std::span(live).first(1),E::missingSource,"missing second source cancels entire load");
    for(int i=0;i<6;++i){
        auto wrong=live;
        switch(i){
          case 0:wrong[1].publishedVersion++;break; case 1:wrong[1].rawPcm[31]^=1;break;
          case 2:wrong[1].wetPcm[11]^=1;break;case 3:wrong[1].current.firstFrame++;break;
          case 4:wrong[1].current.frames++;break; case 5:wrong[1].current.rate=44100;break;
        }
        refuse(disk,wrong,E::changedSource,"replacement/different member/format caught");
    }
    for(int i=0;i<7;++i) {
        auto wrong=live;
        switch(i){
          case 0:wrong[1].key=wrong[0].key;break; case 1:wrong[1].current.take=11;break;
          case 2:wrong[1].key={};break; case 3:wrong[1].publishedVersion=0;break;
          case 4:wrong[1].rawPcm={};break;case 5:wrong[1].wetPcm={};break;case 6:std::swap(wrong[0],wrong[1]);break;
        }
        refuse(disk,wrong,E::invalidCatalog,"ambiguous, incomplete or invalid current catalogs");
    }
    auto missing=live;missing[1].key[0]^=1;refuse(disk,missing,E::missingSource,"matching hashes but different take cannot match");
    for(std::size_t i=0;i<disk.size();++i) check(!d::load(project,std::span(disk).first(i),live).editor,"all truncations");
    auto bad=disk;bad.push_back(0);refuse(bad,live,E::badFormat,"trailing garbage");
    bad=disk;bad[0]=0;refuse(bad,live,E::badFormat,"bad magic");
    bad=disk;bad[8]=2;refuse(bad,live,E::unsupportedVersion,"future version");
    bad=disk;bad.back()^=1;refuse(bad,live,E::checksum,"bad digest");
    bad=disk;bad[33]=0xff;refuse(bad,live,E::limit,"count before allocation");
    bad=disk;bad[99]^=1;refuse(bad,live,E::checksum,"single bit corruption");
    // User-editable files are not authenticated commands: even recomputed
    // checksums cannot bypass semantic checks. Fixed row offsets independent
    // of the encoder implementation.
    constexpr std::size_t row=136,header=36;
    for(int i=0;i<5;++i){
        bad=disk;
        if(i==0) put64(bad,header+row+104,9000); // duplicate first clip ID
        if(i==1) put64(bad,header+row+128,9);    // overlap
        if(i==2) put64(bad,header+112,90);        // reversed/outside
        if(i==3) put64(bad,header+row+128,t::maxFrame); // addition overflows
        if(i==4) put64(bad,header+104,0);         // reserved clip ID
        fixChecksum(bad);refuse(bad,live,E::invalidLayout,"forged geometry");
    }
    bad=disk;std::swap_ranges(bad.begin()+header+24,bad.begin()+header+56,bad.begin()+header+56);
    fixChecksum(bad);refuse(bad,live,E::changedSource,"ordered source member fingerprints");
    const d::Bytes tooLarge(d::wire::maxBytes+1);refuse(tooLarge,live,E::limit,"byte limit");
    const auto empty=t::Editor::create(44100,{},{});
    const auto emptyFile=d::save(project,*empty,1,{});
    auto emptyAgain=d::load(project,emptyFile.bytes,{});
    check(emptyAgain.editor&&emptyAgain.editor->rate()==44100&&emptyAgain.editor->clips().empty(),"empty 44.1k project");
    std::vector<t::Clip> many;
    for(std::size_t i=0;i<t::maxClips;++i) many.push_back({i+1,a.current,{0,1},2*i});
    auto maximum=t::Editor::create(48000,many,stamps);
    const auto maxFile=d::save(project,*maximum,1,live);
    auto maxAgain=d::load(project,maxFile.bytes,live);
    check(maxFile.bytes.size()==d::wire::maxBytes&&maxAgain.editor&&
          std::ranges::equal(maxAgain.editor->clips(),many),"max clip count round-trips");
    check(std::ranges::equal(editor->clips(),std::array{t::Clip{9000,a.current,{4,13},2},
          t::Clip{9001,a.current,{17,25},15},initial[1]})&&editor->undoDepth()==2,
          "original unchanged after all rejected and successful operations");
    std::cout<<"project document: "<<checks<<" checks passed\n";
}

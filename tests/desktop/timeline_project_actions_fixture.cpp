// Build: c++ -std=c++20 -I. -Icore/dsp/include tests/desktop/timeline_project_actions_fixture.cpp -o /tmp/test
// Pass a fresh, empty, 0700 directory. All created files are synthetic.
#include "apps/desktop/timeline_project_actions.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
namespace a=voxgleam::desktop::timeline_project_actions;
namespace s=a::s;
namespace d=s::d;
namespace t=voxgleam::timeline;
namespace fs=std::filesystem;
int checks;
void require(bool pass,const char* why){if(!pass){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}++checks;}
int main(int argc,char** argv) {
#if !defined(__linux__) && !defined(__APPLE__)
    (void)argc;(void)argv;return 77;
#else
    if(argc!=2 || !fs::is_empty(argv[1])) return 2;
    require(std::string_view(a::feedback({s::Status::publishedSyncUnconfirmed,{}, {}})).find("文件已生成")!=std::string_view::npos &&
            std::string_view(a::feedback({s::Status::publishedSyncUnconfirmed,{}, {}})).find("不要重复保存")!=std::string_view::npos,
            "published-without-sync is never labelled failed or retry");
    const auto root=fs::canonical(argv[1]); const auto file=root/"cuts.vgedits";
    d::Key project{};project.front()=5;
    d::Binding source{};source.key.front()=9;source.rawPcm[0]=7;source.wetPcm[0]=3;
    source.publishedVersion=333;source.current={12,22,48000,160,300};
    const std::array catalog{source.current};const std::array clips{t::Clip{6,source.current,{10,70},17},
                                                                    t::Clip{8,source.current,{110,161},101}};
    auto editor=t::Editor::create(48000,clips,catalog);require(!!editor,"two valid clips");
    a::View view{project,100,editor->revision(),200};
    a::Actions ui;using R=s::Request;using S=s::Status;
    const auto obs=[&]{return a::Observation{view,{source},editor?&*editor:nullptr};};
    auto choose=[&](R req,fs::path path){
        auto tk=ui.begin(req,view);require(!!tk,"explicit command started");
        auto job=ui.selected(*tk,view,path);return std::pair{*tk,std::move(job)};
    };
    require(!ui.begin(R::saveNew,{}),"no active project");
    auto [tk,job]=choose(R::saveNew,file);require(!!job && !fs::exists(file),"chooser does not write");
    require(!ui.begin(R::openChosen,view)&&!ui.selected(tk,view,file),"no second action or replay");
    auto saved=std::move(*job).run(obs);
    require(saved.status==S::saved && fs::file_size(file)>0 && ui.finish(tk,view),"saved metadata once");
    require(!ui.finish(tk,view),"result consumed");
    auto [same,again]=choose(R::saveNew,file);
    require(again && std::move(*again).run(obs).status==S::exists && ui.finish(same,view),"no silent overwrite");
    auto [swap,swapJob]=choose(R::saveNew,root/"unpublished.vgedits");
    int observes=0;auto alien=t::Editor::create(48000,clips,catalog);
    const auto swapped=std::move(*swapJob).run([&]{auto o=obs();if(++observes>1) o.activeEditor=&*alien;return o;});
    require(swapped.status==S::stale && !fs::exists(root/"unpublished.vgedits") && ui.finish(swap,view),
            "same revision on unrelated live editor cannot publish");
    view={project,101,0,201};source.current.take=82;source.current.revision=55;
    require(!ui.begin(R::saveNew,view),"empty editor can't save");
    auto [ot,open]=choose(R::openChosen,file);require(!!open,"explicit reopen only");
    auto result=std::move(*open).run(obs);
    require(result.status==S::opened && result.editor && ui.finish(ot,view),"current result can be adopted");
    const auto restored=result.editor->clips();
    require(restored.size()==2 && restored[0].source==source.current && restored[0].timelineBegin==17 &&
            restored[1].sourceRange==t::Range{110,161} && restored[1].timelineBegin==101,"rebound clips/gap exact");
    auto [noT,noCatalog]=choose(R::openChosen,file);
    auto missing=std::move(*noCatalog).run([&]{return a::Observation{view,{}};});
    require(missing.status==S::invalidDocument && missing.document==d::Error::missingSource && !missing.editor &&
            ui.finish(noT,view),"absent source is never located automatically");
    auto [late,delayed]=choose(R::openChosen,file);
    auto previous=std::move(*delayed).run(obs);require(!!previous.editor,"earlier load complete");
    ++view.media;require(!ui.finish(late,view),"change after read prevents adoption");
    auto [retired,queued]=choose(R::openChosen,file);ui.cancel();
    auto newer=ui.begin(R::openChosen,view);ui.dismiss(retired);
    require(newer && ui.busy() && !ui.selected(retired,view,file),"old chooser cannot cancel or fulfill replacement");
    require(std::move(*queued).run(obs).status==S::cancelled,"retired work performs no IO");
    require(!ui.selected(*newer,view,{}) && !ui.busy(),"picker cancelled");
    auto [staleOwner,other]=choose(R::openChosen,file);
    auto changed=std::move(*other).run([&]{auto o=obs();++o.view.instance;return o;});
    require(changed.status==S::stale && !changed.editor && ui.finish(staleOwner,view),"different owner at worker start");
    auto [changedSrc,x]=choose(R::openChosen,file);
    auto altered=std::move(*x).run([&]{auto o=obs();o.selectedSources[0].wetPcm[0]++;return o;});
    require(altered.document==d::Error::changedSource && !altered.editor && ui.finish(changedSrc,view),"wrong wet cannot rebind");
    auto [againT,race]=choose(R::openChosen,file);
    fs::rename(file,root/"moved.vgedits");fs::copy_file(root/"moved.vgedits",file);
    require(std::move(*race).run(obs).status==S::unsafe && ui.finish(againT,view),"same bytes wrong file identity");
    fs::create_symlink(file,root/"alias.vgedits");
    fs::create_directory_symlink(root,root/"diralias");
    for(auto invalid:{root/"wet.wav",root/"alias.vgedits",root/"diralias"/"cuts.vgedits",root/"not-created.vgedits",
                      root/"gone"/".."/"cuts.vgedits",root/"x:y.vgedits"}) {
        auto [ignore,none]=choose(R::openChosen,invalid);require(!none && !ui.busy(),"rejected selection");
    }
    // Lifetimes may re-use identical numeric scope fields; a chooser from a
    // destroyed view still cannot fulfill the next view's first command.
    a::Ticket fromDead{};
    {a::Actions old;fromDead=*old.begin(R::openChosen,view);}
    a::Actions fresh;auto first=fresh.begin(R::openChosen,view);
    require(first && first->serial==fromDead.serial && first->view==fromDead.view &&
            !fresh.selected(fromDead,view,file) && fresh.busy(),"no cross-lifetime picker alias");
    std::cout<<"PASS "<<checks<<" project action assertions\n";
#endif
}

#include "core/rack/vst3_scan.hpp"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <thread>

#if !JUCE_PLUGINHOST_VST3 || !defined(VG_OWN_VST3_BUILD_RECEIPT)
#error "Developer fixture only: enable JUCE VST3 hosting and supply a fixed build receipt"
#endif
#include VG_OWN_VST3_BUILD_RECEIPT

// Lab-only executable; do not link it into the workbench. It accepts no
// plug-in path at runtime. Only the first-party fixture from this build may
// be opened. The hashes and private-build-tree assumption do not implement a
// security sandbox. No OS audio route, plug-in editor, or third-party load.
namespace {
namespace sc=voxgleam::rack::scan;
namespace fs=sc::fs;
using namespace std::chrono_literals;
constexpr auto expectedUid="ABCDEF019182FAEB56674C6D56673031";
constexpr std::size_t maxState=1024*1024;

struct Key {
    sc::Uid uid{};
    std::string binarySha256;
    bool operator==(const Key&) const=default;
};
struct Approval {
    fs::path bundle,scanner;
    std::array<fs::path,2> relativeFiles;
    std::array<std::string,2> sha256;
    Key key;
};

void expect(bool pass,const char* why) {
    if (!pass) throw std::runtime_error(why);
}
juce::String asString(const fs::path& path) {
    const auto s=path.u8string();
    return juce::String::fromUTF8(reinterpret_cast<const char*>(s.c_str()));
}
Approval fixedApproval() {
    return {fs::path(vgLabBuild::bundle),fs::path(vgLabBuild::scanner),
        {fs::path(vgLabBuild::binaryRelative),fs::path("Contents/Resources/moduleinfo.json")},
        {vgLabBuild::binarySha256,vgLabBuild::manifestSha256},
        {*sc::wire::uid(expectedUid),vgLabBuild::binarySha256}};
}

// Verify the complete two-file fixture package. An alternate module, a
// modified manifest or executable, extra files and aliases all fail before
// any scanner or in-process loader is called. Private build location is
// stable across verification and loading; not a defence against local races.
bool approvedFiles(const Approval& a,const fs::path& path,const Key& expected) {
    if (path!=a.bundle || expected!=a.key || expected.uid!=*sc::wire::uid(expectedUid) ||
        expected.binarySha256!=a.sha256[0] || !sc::wire::explicitModule(path)) return false;
    const auto digest=[](const std::string& text) {
        return text.size()==64 && std::all_of(text.begin(),text.end(),[](char ch) {
            return (ch>='0' && ch<='9') || (ch>='a' && ch<='f');
        });
    };
    std::array<bool,2> seen{};
    for (const auto& entry:fs::recursive_directory_iterator(path)) {
        const auto kind=entry.symlink_status();
        if (fs::is_symlink(kind)) return false;
        if (fs::is_directory(kind)) continue;
        if (!fs::is_regular_file(kind)) return false;
        const auto name=entry.path().lexically_relative(path);
        const auto it=std::find(a.relativeFiles.begin(),a.relativeFiles.end(),name);
        if (it==a.relativeFiles.end()) return false;
        const auto i=static_cast<std::size_t>(it-a.relativeFiles.begin());
        const auto size=entry.file_size();
        if (seen[i] || !digest(a.sha256[i]) || !size || size>256*1024*1024) return false;
        juce::File file(asString(entry.path()));
        auto stream=file.createInputStream();
        if (!stream || juce::SHA256(*stream,static_cast<juce::int64>(size)).toHexString()!=
            juce::String(a.sha256[i]) || stream->getPosition()!=static_cast<juce::int64>(size) ||
            !stream->isExhausted()) return false;
        seen[i]=true;
    }
    return seen[0] && seen[1];
}

void actualFactoryReceipt(const Approval& a) {
    // Create no scanner process until exact fixture bytes are approved.
    expect(approvedFiles(a,a.bundle,a.key),"build receipt or package mismatch");
    const auto temp=fs::canonical(fs::temp_directory_path());
    sc::Coordinator coordinator(a.scanner,temp);
    const auto start=coordinator.start(a.bundle,7s);
    expect(start.status==sc::Status::queued,"cannot start app-owned scanner");
    const auto deadline=std::chrono::steady_clock::now()+9s;
    do {
        if (auto done=coordinator.poll(start.ticket)) {
            expect(done->status==sc::Status::listed &&
                   done->classes==std::vector<sc::Class>{{a.key.uid,"VoxGleam"}},
                   "factory must return the unique exact first-party class");
            return;
        }
        std::this_thread::sleep_for(4ms);
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("scanner did not settle");
}

// JUCE only exposes an integer UID on PluginDescription. This pinned JUCE
// mapping is a secondary cross-check, not identity. Exact physical bundle
// and full factory UID, plus a single effect class, were already verified.
std::uint32_t juceClassNumber(const sc::Uid& uid) {
    std::uint32_t n=0;
    for (std::size_t i=0;i<uid.size();i+=4) {
        std::uint32_t word=0;
        for (std::size_t u=0;u<4;++u) word=(word<<8)|uid[i+u];
        n=n*31+word;
    }
    return n;
}

enum class Render { processed,dry,silent };
class Slot final {
public:
    class Saved {
        friend class Slot;
        Key key_;
        juce::MemoryBlock state_;
        Saved(Key key,juce::MemoryBlock state):key_(std::move(key)),state_(std::move(state)) {}
    public:
        Saved(const Saved&)=default;
        Saved(Saved&&) noexcept=default;
        std::size_t bytes() const noexcept { return state_.getSize(); }
    };
    Slot(std::unique_ptr<juce::AudioPluginInstance> instance,Key key)
        :plugin_(std::move(instance)),key_(std::move(key)) {}
    ~Slot() { stop(); }
    Slot(const Slot&)=delete;
    Slot& operator=(const Slot&)=delete;

    bool prepare(unsigned rate,int block) {
        stop();
        if (!plugin_ || (rate!=44100 && rate!=48000) || (block!=128 && block!=256)) return false;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add(juce::AudioChannelSet::stereo());
        layout.outputBuses.add(juce::AudioChannelSet::stereo());
        if (plugin_->getBusCount(true)!=1 || plugin_->getBusCount(false)!=1 ||
            !plugin_->setBusesLayout(layout) || plugin_->getTotalNumInputChannels()!=2 ||
            plugin_->getTotalNumOutputChannels()!=2) return false;
        plugin_->setNonRealtime(true);
        plugin_->setRateAndBufferSizeDetails(rate,block);
        plugin_->prepareToPlay(rate,block);
        block_=block;
        ready_=true;
        midi_.ensureSize(128);
        return true;
    }
    void stop() noexcept {
        if (ready_) plugin_->releaseResources();
        ready_=false;
        faulty_=false;
        block_=0;
    }
    std::optional<int> latency() const {
        if (!ready_ || faulty_) return {};
        const auto pluginReported=plugin_->getLatencySamples();
        if (pluginReported<0) return {};
        return pluginReported;
    }
    Render render(juce::AudioBuffer<float>& frames,bool userBypass) {
        const auto silence=[&] { frames.clear(); return Render::silent; };
        if (!ready_ || faulty_) return silence();
        if (frames.getNumChannels()!=2 || frames.getNumSamples()!=block_ || !finite(frames)) {
            faulty_=true; return silence();
        }
        if (userBypass) return Render::dry; // explicit dry only, never on an error
        midi_.clear();
        plugin_->processBlock(frames,midi_);
        if (!finite(frames) || !midi_.isEmpty()) { faulty_=true; return silence(); }
        return Render::processed;
    }
    bool setTestEq(bool active) {
        for (auto* parameter:plugin_->getParameters()) {
            if (parameter->getName(128).startsWith("Test EQ")) {
                parameter->setValueNotifyingHost(active?1.0f:0.0f);
                return true;
            }
        }
        return false;
    }
    std::optional<Saved> capture() const {
        if (!ready_ || faulty_) return {};
        juce::MemoryBlock state;
        plugin_->getStateInformation(state);
        if (!state.getSize() || state.getSize()>maxState) return {};
        return Saved{key_,std::move(state)};
    }
    bool restore(const Saved& state) {
        // Restore only a sealed snapshot captured by this exact lab instance
        // configuration. JUCE's state API returns void; processing output
        // below tests that the fixture really consumed the snapshot.
        if (ready_ || key_!=state.key_ || !state.bytes() || state.bytes()>maxState) return false;
        plugin_->setStateInformation(state.state_.getData(),static_cast<int>(state.bytes()));
        return true;
    }
private:
    static bool finite(const juce::AudioBuffer<float>& x) {
        for (int ch=0;ch<x.getNumChannels();++ch) {
            const auto* s=x.getReadPointer(ch);
            for (int i=0;i<x.getNumSamples();++i)
                if (!std::isfinite(s[i]) || std::abs(s[i])>8) return false;
        }
        return true;
    }
    std::unique_ptr<juce::AudioPluginInstance> plugin_;
    Key key_;
    juce::MidiBuffer midi_;
    int block_{};
    bool ready_{},faulty_{};
};

struct Host {
    explicit Host(Approval permit) : approval(std::move(permit)) {
        actualFactoryReceipt(approval);
        juce::OwnedArray<juce::PluginDescription> rows;
        pluginFormat.findAllTypesForFile(rows,asString(approval.bundle));
        expect(rows.size()==1 && rows[0]->name=="VoxGleam" && rows[0]->pluginFormatName=="VST3" &&
               rows[0]->fileOrIdentifier==asString(approval.bundle) && !rows[0]->isInstrument &&
               !rows[0]->hasARAExtension &&
               static_cast<std::uint32_t>(rows[0]->uniqueId)==juceClassNumber(approval.key.uid),
               "JUCE path/effect mapping mismatch");
        description=*rows[0];
    }
    std::unique_ptr<Slot> add(const fs::path& module,const Key& key,unsigned rate,int block) {
        if (!approvedFiles(approval,module,key) || (rate!=44100 && rate!=48000) ||
            (block!=128 && block!=256)) return {};
        juce::String reason;
        auto native=pluginFormat.createInstanceFromDescription(description,rate,block,reason);
        if (!native) return {};
        return std::make_unique<Slot>(std::move(native),key);
    }
private:
    Approval approval;
    juce::VST3PluginFormat pluginFormat;
    juce::PluginDescription description;
};

float sample(unsigned ch,std::uint64_t i,unsigned rate) {
    return static_cast<float>((ch?.023:.051)*
        std::sin(2*std::numbers::pi*(ch?8900.:2800.)*double(i)/rate));
}
void fill(juce::AudioBuffer<float>& stereo,unsigned rate,int block,unsigned pass,bool leftOnly=false) {
    for (unsigned ch=0;ch<2;++ch)
        for (int i=0;i<block;++i)
            stereo.setSample(static_cast<int>(ch),i,leftOnly && ch==1?0.f:
                sample(ch,std::uint64_t(pass)*static_cast<unsigned>(block)+static_cast<unsigned>(i),rate));
}
bool silent(const juce::AudioBuffer<float>& b) {
    for (int ch=0;ch<b.getNumChannels();++ch)
        for (int i=0;i<b.getNumSamples();++i) if (b.getSample(ch,i)!=0) return false;
    return true;
}
std::array<double,2> measure(Slot& slot,unsigned rate,int block,bool shouldDry,
                             bool leftOnly=false,std::vector<float>* recorded=nullptr) {
    juce::AudioBuffer<float> b(2,block);
    std::array<double,2> in{},out{};
    for (unsigned pass=0;pass<72;++pass) {
        fill(b,rate,block,pass,leftOnly);
        expect(slot.render(b,shouldDry)==(shouldDry?Render::dry:Render::processed),"render not accepted");
        for (int ch=0;ch<2;++ch) {
            for (int i=0;i<block;++i) {
                const auto v=b.getSample(ch,i);
                const auto source=leftOnly && ch==1?0.f:sample(static_cast<unsigned>(ch),
                    std::uint64_t(pass)*static_cast<unsigned>(block)+static_cast<unsigned>(i),rate);
                if (shouldDry) expect(v==source,"explicit bypass is not exact dry");
                if (leftOnly && ch==1) expect(v==0,"left input leaked into right");
                if (pass<32) continue;
                in[ch]+=double(source)*source;
                out[ch]+=double(v)*v;
                if (recorded) recorded->push_back(v);
            }
        }
    }
    return {10*std::log10(out[0]/in[0]),leftOnly?0.:10*std::log10(out[1]/in[1])};
}

void exercise(Host& host,const Approval& a,unsigned rate,int block) {
    auto slot=host.add(a.bundle,a.key,rate,block);
    expect(slot!=nullptr,"JUCE instance creation failed");
    juce::AudioBuffer<float> b(2,block);
    fill(b,rate,block,0);
    expect(slot->render(b,true)==Render::silent && silent(b),"unprepared must not emit dry");
    expect(!slot->prepare(32000,block),"unsupported format accepted");
    expect(slot->prepare(rate,block) && slot->setTestEq(false),"stereo prepare");
    auto flat=measure(*slot,rate,block,false);
    expect(std::abs(flat[0])<.005 && std::abs(flat[1])<.005,"default path not transparent");
    const auto dryState=slot->capture();
    expect(dryState.has_value(),"save dry state");
    expect(slot->setTestEq(true),"enable fixture EQ");
    auto audible=measure(*slot,rate,block,false);
    expect(std::abs(audible[0]-3)<.07 && std::abs(audible[1])<1 &&
           audible[0]-audible[1]>2,"unexpected EQ response");
    const auto activeState=slot->capture();
    expect(activeState && activeState->bytes()>0 && !slot->restore(*activeState),"state must not be loaded while prepared");
    measure(*slot,rate,block,true); // user-intended bypass doesn't destroy state

    auto replay=host.add(a.bundle,a.key,rate,block);
    expect(replay && replay->restore(*activeState) && replay->prepare(rate,block),"restore active into fresh instance");
    auto restored=measure(*replay,rate,block,false);
    expect(std::abs(restored[0]-audible[0])<.004 && std::abs(restored[1]-audible[1])<.004,"restored response differs");
    slot->stop();
    expect(slot->restore(*dryState) && slot->prepare(rate,block),"restore dry state");
    flat=measure(*slot,rate,block,false);
    expect(std::abs(flat[0])<.005 && std::abs(flat[1])<.005,"dry state didn't restore");
    expect(replay->latency()==0 && slot->latency()==0,"unexpected latency in first-party fixture");
    // Use a fresh state for crosstalk. Muting the right source after
    // exciting it would observe its own EQ filter ringing, not left leakage.
    auto isolated=host.add(a.bundle,a.key,rate,block);
    expect(isolated && isolated->restore(*activeState) && isolated->prepare(rate,block),"prepare isolation fixture");
    expect(std::abs(measure(*isolated,rate,block,false,true)[0]-3)<.07,"stereo contamination or shared state");
    fill(b,rate,block,0);
    b.setSample(0,3,std::numeric_limits<float>::quiet_NaN());
    expect(replay->render(b,false)==Render::silent && silent(b),"invalid input must silence");
    fill(b,rate,block,1);
    expect(replay->render(b,true)==Render::silent && silent(b) && !replay->latency(),"fault should latch silent even with bypass");
    expect(replay->prepare(rate,block),"explicit reprepare failed");
    fill(b,rate,block,2);
    expect(replay->render(b,true)==Render::dry,"fault didn't clear on explicit prepare");
    juce::AudioBuffer<float> wrong(2,block+1);
    fill(wrong,rate,block+1,0);
    expect(replay->render(wrong,true)==Render::silent && silent(wrong),"wrong size must not emit dry");
    std::cout<<"PASS "<<rate<<" Hz / "<<block
             <<" stereo; EQ L "<<audible[0]<<" dB / R "<<audible[1]
             <<" dB; state "<<activeState->bytes()<<" bytes; plugin latency 0 samples\n";
}
}

int main(int argc,char**) try {
    expect(argc==1,"this developer fixture does not accept runtime plug-in paths");
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto receipt=fixedApproval();
    expect(approvedFiles(receipt,receipt.bundle,receipt.key),"owned fixture doesn't match fixed receipt");
    auto alternate=receipt.key;
    alternate.uid[0]^=1;
    expect(!approvedFiles(receipt,receipt.bundle,alternate),"different full UID approved");
    alternate=receipt.key;
    alternate.binarySha256.assign(64,'0');
    expect(!approvedFiles(receipt,receipt.bundle,alternate),"different binary fingerprint approved");
    auto mismatched=receipt;
    mismatched.sha256[1].assign(64,'0');
    expect(!approvedFiles(mismatched,receipt.bundle,receipt.key),"bad module manifest approved");
    mismatched=receipt;
    mismatched.sha256[0].assign(64,'0');
    mismatched.key.binarySha256=mismatched.sha256[0];
    expect(!approvedFiles(mismatched,receipt.bundle,mismatched.key),"receipt failed to hash the actual module");
    expect(!approvedFiles(receipt,receipt.bundle.parent_path()/"foreign.vst3",receipt.key),
           "unexpected module path was approved");
    Host host(receipt);
    expect(!host.add(receipt.bundle,alternate,48000,128),"host instantiated mismatched fingerprint");
    for (auto rate:{44100u,48000u}) for (auto block:{128,256}) exercise(host,receipt,rate,block);
    std::cout<<"PASS exact approved local fixture -> isolated full UID -> JUCE VST3 -> dry/processed/muted + state restore\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<"FAIL "<<error.what()<<'\n';
    return 1;
}

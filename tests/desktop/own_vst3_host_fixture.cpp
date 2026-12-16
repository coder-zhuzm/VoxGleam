#include "core/rack/vst3_scan.hpp"
#include "core/rack/processor_alignment.hpp"
#include "tests/own_vst3_host/offline_state.hpp"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#if !JUCE_PLUGINHOST_VST3 || !defined(VG_OWN_VST3_BUILD_RECEIPT)
#error "Developer fixture only: enable JUCE VST3 hosting and supply a fixed build receipt"
#endif
#include VG_OWN_VST3_BUILD_RECEIPT
#if defined(VG_OWN_VST3_MAC_FIXTURE)
#include "tests/own_mac_vst3_host/build_guard.hpp"
#include "own-mac-vst3-worker.hpp"
#elif defined(VG_OWN_VST3_WIN_FIXTURE)
#include "tests/own_win_vst3_host/factory_child.hpp"
#endif

// Lab-only executable; do not link it into the workbench. It accepts no
// plug-in path at runtime. Only the first-party fixture from this build may
// be opened. The hashes and private-build-tree assumption do not implement a
// security sandbox. No OS audio route, plug-in editor, or third-party load.
namespace {
namespace sc=voxgleam::rack::scan;
namespace fs=sc::fs;
using namespace std::chrono_literals;
constexpr auto expectedUid="ABCDEF019182FAEB56674C6D56673031";
#if defined(VG_OWN_VST3_WIN_FIXTURE)
namespace win=voxgleam::lab::win;
static_assert(std::string_view(expectedUid)==win::uidText);
#endif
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
#if defined(VG_OWN_VST3_MAC_FIXTURE)
    return {fs::path(vgLabBuild::bundle),fs::path(vgLabBuild::scanner),
        {fs::path(vgLabBuild::binaryRelative),fs::path("Contents/Info.plist")},
        {vgLabBuild::binarySha256,vgLabBuild::plistSha256},
        {*sc::wire::uid(expectedUid),vgLabBuild::binarySha256}};
#elif defined(VG_OWN_VST3_WIN_FIXTURE)
    return {fs::path(vgWinLabBuild::bundle),fs::path(vgWinLabBuild::scanner),
        {fs::path(win::imageRelative),{}},{vgWinLabBuild::binarySha256,{}},
        {*sc::wire::uid(expectedUid),vgWinLabBuild::binarySha256}};
#else
    return {fs::path(vgLabBuild::bundle),fs::path(vgLabBuild::scanner),
        {fs::path(vgLabBuild::binaryRelative),fs::path("Contents/Resources/moduleinfo.json")},
        {vgLabBuild::binarySha256,vgLabBuild::manifestSha256},
        {*sc::wire::uid(expectedUid),vgLabBuild::binarySha256}};
#endif
}

// Verify the known platform fixture layout. An alternate module, modified
// metadata or executable, unexpected files and aliases all fail before
// any scanner or in-process loader is called. Private build location is
// stable across verification and loading; not a defence against local races.
bool approvedFiles(const Approval& a,const fs::path& path,const Key& expected) {
    if (path!=a.bundle || expected!=a.key || expected.uid!=*sc::wire::uid(expectedUid) ||
        expected.binarySha256!=a.sha256[0] || !sc::wire::explicitModule(path)) return false;
#if defined(VG_OWN_VST3_MAC_FIXTURE)
    return a.sha256[0]==vgLabBuild::binarySha256 && a.sha256[1]==vgLabBuild::plistSha256 &&
        voxgleam::lab::mac::fixedBundle(path);
#elif defined(VG_OWN_VST3_WIN_FIXTURE)
    return a.bundle==fs::path(vgWinLabBuild::bundle) && a.scanner==fs::path(vgWinLabBuild::scanner) &&
        a.sha256[0]==vgWinLabBuild::binarySha256 && a.sha256[1].empty() &&
        a.relativeFiles[0]==fs::path(win::imageRelative) && a.relativeFiles[1].empty() &&
        win::fixedBundle(path);
#else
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
#endif
}

#if defined(VG_OWN_VST3_MAC_FIXTURE)
bool ownMacHelper(const fs::path& candidate) {
    return candidate==fs::path(vgLabBuild::scanner) &&
        voxgleam::lab::mac::fixedFile(candidate,vgLabBuild::scannerBytes,vgLabBuild::scannerSha256);
}
#endif

void actualFactoryReceipt(const Approval& a) {
    // Create no scanner process until exact fixture bytes are approved.
    expect(approvedFiles(a,a.bundle,a.key),"build receipt or package mismatch");
#if defined(VG_OWN_VST3_WIN_FIXTURE)
    expect(win::verifyOwnFactoryInChild(),"fixed Windows factory child refused the exact local UID or timed out");
    expect(approvedFiles(a,a.bundle,a.key),"Windows package changed around the isolated factory query");
#else
#if defined(VG_OWN_VST3_MAC_FIXTURE)
    expect(ownMacHelper(a.scanner),"not this build's fixed factory-only helper");
#endif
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
#if defined(VG_OWN_VST3_MAC_FIXTURE)
            expect(ownMacHelper(a.scanner) && approvedFiles(a,a.bundle,a.key),
                   "build receipt changed around isolated factory query");
#endif
            return;
        }
        std::this_thread::sleep_for(4ms);
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("scanner did not settle");
#endif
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
        [[nodiscard]] std::span<const std::uint8_t> opaque() const noexcept {
            return {static_cast<const std::uint8_t*>(state_.getData()),state_.getSize()};
        }
        [[nodiscard]] const Key& capturedIdentity() const noexcept { return key_; }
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
    explicit Host(Approval permit) : approval(std::move(permit))
#if defined(VG_OWN_VST3_WIN_FIXTURE)
        , pinnedPackage(approval.bundle)
#endif
    {
#if defined(VG_OWN_VST3_WIN_FIXTURE)
        expect(bool(pinnedPackage),"could not retain the verified Windows PE and package");
#endif
        actualFactoryReceipt(approval);
#if defined(VG_OWN_VST3_MAC_FIXTURE) || defined(VG_OWN_VST3_WIN_FIXTURE)
        // No auto-generated manifest. Avoid findAllTypesForFile, whose slow
        // path can instantiate during discovery; the child has proved the
        // single exact effect class without creating an instance. On Windows
        // name the verified PE, not its directory (JUCE would scan that).
        description.name="VoxGleam";
        description.descriptiveName="VoxGleam";
        description.manufacturerName="VoxGleam";
        description.pluginFormatName="VST3";
#if defined(VG_OWN_VST3_WIN_FIXTURE)
        expect(juce::File(asString(pinnedPackage.binary())).existsAsFile(),"fixed PE unavailable");
        description.fileOrIdentifier=asString(pinnedPackage.binary());
#else
        description.fileOrIdentifier=asString(approval.bundle);
#endif
        description.uniqueId=std::bit_cast<std::int32_t>(juceClassNumber(approval.key.uid));
        description.deprecatedUid=description.uniqueId;
        description.isInstrument=false;
#else
        juce::OwnedArray<juce::PluginDescription> rows;
        pluginFormat.findAllTypesForFile(rows,asString(approval.bundle));
        expect(rows.size()==1 && rows[0]->name=="VoxGleam" && rows[0]->pluginFormatName=="VST3" &&
               rows[0]->fileOrIdentifier==asString(approval.bundle) && !rows[0]->isInstrument &&
               !rows[0]->hasARAExtension &&
               static_cast<std::uint32_t>(rows[0]->uniqueId)==juceClassNumber(approval.key.uid),
               "JUCE path/effect mapping mismatch");
        description=*rows[0];
#endif
    }
    std::unique_ptr<Slot> add(const fs::path& module,const Key& key,unsigned rate,int block) {
        if (!approvedFiles(approval,module,key) || (rate!=44100 && rate!=48000) ||
            (block!=128 && block!=256)) return {};
#if defined(VG_OWN_VST3_WIN_FIXTURE)
        if (!pinnedPackage || !juce::File(description.fileOrIdentifier).existsAsFile()) return {};
#endif
        juce::String reason;
        auto native=pluginFormat.createInstanceFromDescription(description,rate,block,reason);
        if (!native) return {};
#if defined(VG_OWN_VST3_MAC_FIXTURE) || defined(VG_OWN_VST3_WIN_FIXTURE)
        const auto returned=native->getPluginDescription();
        if (returned.name!=description.name || returned.pluginFormatName!="VST3" ||
            returned.fileOrIdentifier!=description.fileOrIdentifier || returned.uniqueId!=description.uniqueId ||
            returned.isInstrument || returned.hasARAExtension)
            return {};
#endif
        return std::make_unique<Slot>(std::move(native),key);
    }
private:
    Approval approval;
#if defined(VG_OWN_VST3_WIN_FIXTURE)
    win::PackageLease pinnedPackage; // outlives JUCE handles/instances
#endif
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
namespace proc=voxgleam::rack::processors;
namespace scene=voxgleam::rack::scene;
using voxgleam::rack::CloseReceipt;
using voxgleam::rack::Id;

scene::PluginKey exactSceneKey(const Key& approved) {
    const auto nibble=[](char c) {
        if (c>='0' && c<='9') return int(c-'0');
        if (c>='a' && c<='f') return int(c-'a'+10);
        return -1;
    };
    scene::PluginKey result{approved.uid,{}};
    expect(approved.binarySha256.size()==2*result.sha256.size(),"receipt digest length");
    for (std::size_t i=0;i<result.sha256.size();++i) {
        const auto hi=nibble(approved.binarySha256[2*i]),lo=nibble(approved.binarySha256[2*i+1]);
        expect(hi>=0 && lo>=0,"receipt digest encoding");
        result.sha256[i]=static_cast<std::uint8_t>(hi*16+lo);
    }
    return result;
}

// Only this standalone lab can construct this adapter. It uses the existing
// verified native Slot, on the owning stopped thread, with no device callback.
// The Chain calls a prepared block function, but this is NOT a JUCE/vendor
// hard-real-time claim and must not be promoted to a production audio graph.
class StoppedJuceInsert final : public proc::Processor {
public:
    StoppedJuceInsert(std::unique_ptr<Slot> slot,scene::PluginKey exact,Slot::Saved state)
        :slot_(std::move(slot)),exact_(exact),source_(exactSceneKey(state.capturedIdentity())),
         saved_(std::move(state)),owner_(std::this_thread::get_id()) {}

    scene::PluginKey identity() const noexcept override {return exact_;}
    bool restore(std::span<const std::uint8_t> opaque) override {
        return onOwner() && voxgleam::lab::matchesCapturedState(exact_,source_,opaque,saved_.opaque()) &&
            slot_->restore(saved_);
    }
    std::optional<proc::PreparedLayout> prepare(proc::Format format) override {
        if (!onOwner() || !format.valid()) return {};
        const auto frames=static_cast<int>(format.frames);
        block_.setSize(2,frames); // owner only
        if (!slot_->prepare(format.rate,frames)) return {};
        const auto latency=slot_->latency();
        if (!latency) return {};
        frameCount_=format.frames;
        return proc::PreparedLayout{format,2,2,static_cast<unsigned>(*latency),true};
    }
    bool capture(scene::Bytes& out) override {
        if (!onOwner()) return false;
        const auto fresh=slot_->capture();
        if (!fresh) return false;
        const auto view=fresh->opaque();
        out.assign(view.begin(),view.end());
        return true;
    }
    proc::BlockReport render(std::span<float> left,std::span<float> right) noexcept override {
        if (!onOwner() || left.size()!=frameCount_ || right.size()!=frameCount_ || !frameCount_) return {};
        try {
            std::copy(left.begin(),left.end(),block_.getWritePointer(0));
            std::copy(right.begin(),right.end(),block_.getWritePointer(1));
            if (slot_->render(block_,false)!=Render::processed) return {};
            // The only approved plug-in is the existing own-lab module;
            // query its cached JUCE latency on the same stopped owner.
            const auto delay=slot_->latency();
            if (!delay) return {};
            std::copy_n(block_.getReadPointer(0),frameCount_,left.begin());
            std::copy_n(block_.getReadPointer(1),frameCount_,right.begin());
            return {true,static_cast<unsigned>(*delay)};
        } catch (...) {
            return {};
        }
    }
private:
    bool onOwner() const noexcept {return std::this_thread::get_id()==owner_;}
    std::unique_ptr<Slot> slot_;
    scene::PluginKey exact_,source_;
    Slot::Saved saved_;
    std::thread::id owner_;
    juce::AudioBuffer<float> block_;
    unsigned frameCount_{};
};

constexpr unsigned probeDelay=383;
constexpr scene::PluginKey probeIdentity() {
    // Statically identified synthetic stage; NOT a real module fingerprint.
    // It never reaches Host/SDK or any loader.
    scene::PluginKey id;
    id.uid[15]=0xD5;
    id.sha256[31]=0xA1;
    return id;
}
class SyntheticDelay final : public proc::Processor {
public:
    explicit SyntheticDelay(std::optional<unsigned> changeAt):changeAt_(changeAt) {}
    scene::PluginKey identity() const noexcept override {return probeIdentity();}
    bool restore(std::span<const std::uint8_t>) override {return false;}
    std::optional<proc::PreparedLayout> prepare(proc::Format spec) override {
        if (!spec.valid()) return {};
        frames_=spec.frames;
        cursor_=primed_=calls_=0;
        return proc::PreparedLayout{spec,2,2,probeDelay,true};
    }
    bool capture(scene::Bytes& state) override {state.clear(); return true;}
    proc::BlockReport render(std::span<float> left,std::span<float> right) noexcept override {
        if (!frames_ || left.size()!=frames_ || right.size()!=frames_) return {};
        for (unsigned i=0;i<frames_;++i) {
            const auto preL=left[i],preR=right[i];
            const bool valid=primed_==probeDelay;
            left[i]=valid?history_[0][cursor_]:0.f;
            right[i]=valid?history_[1][cursor_]:0.f;
            if (!valid) ++primed_;
            history_[0][cursor_]=preL;
            history_[1][cursor_]=preR;
            if (++cursor_==probeDelay) cursor_=0;
        }
        // Physically delay by the original number but inject a mismatched
        // published report at a deterministic block to exercise quarantine.
        const auto changed=changeAt_ && calls_>=*changeAt_;
        ++calls_;
        return {true,probeDelay+(changed?1u:0u)};
    }
private:
    std::array<std::array<float,probeDelay>,2> history_{};
    std::optional<unsigned> changeAt_;
    unsigned cursor_{},primed_{},calls_{},frames_{};
};

class StoppedFactory final : public proc::ExactFactory {
public:
    StoppedFactory(Host& host,const Approval& own,proc::Format spec,Slot::Saved saved,
                   std::optional<unsigned> changeAt={})
        :host_(host),own_(own),format_(spec),saved_(std::move(saved)),key_(exactSceneKey(own.key)),
         source_(exactSceneKey(saved_.capturedIdentity())),changeAt_(changeAt) {}
    bool approvesState(const proc::ExactLoad& request,std::span<const std::uint8_t> opaque) override {
        return request.identity()==key_ &&
            voxgleam::lab::matchesCapturedState(key_,source_,opaque,saved_.opaque());
    }
    std::unique_ptr<proc::Processor> create(const proc::ExactLoad& request) override {
        ++factoryCalls;
        if (request.identity()==probeIdentity()) return std::make_unique<SyntheticDelay>(changeAt_);
        if (request.identity()!=key_) return {};
        auto instance=host_.add(own_.bundle,own_.key,format_.rate,static_cast<int>(format_.frames));
        if (!instance) return {};
        return std::make_unique<StoppedJuceInsert>(std::move(instance),key_,saved_);
    }
    unsigned factoryCalls{};
private:
    Host& host_;
    const Approval& own_;
    proc::Format format_;
    Slot::Saved saved_;
    scene::PluginKey key_,source_;
    std::optional<unsigned> changeAt_;
};

struct LocalBuffers {
    std::array<std::array<float,256>,2> source{},dry{},wet{};
    proc::StereoIn input(unsigned frames) const {
        return {std::span(source[0]).first(frames),std::span(source[1]).first(frames)};
    }
    proc::Alignment::Output output(unsigned frames) {
        return {{std::span(dry[0]).first(frames),std::span(dry[1]).first(frames)},
                {std::span(wet[0]).first(frames),std::span(wet[1]).first(frames)}};
    }
    void markOutputs() noexcept {
        for (auto* pair:{&dry,&wet})
            for (auto& lane:*pair) lane.fill(.25f);
    }
    bool quiet(unsigned frames) const {
        for (unsigned i=0;i<frames;++i)
            if (dry[0][i]!=0 || dry[1][i]!=0 || wet[0][i]!=0 || wet[1][i]!=0) return false;
        return true;
    }
};

class StoppedGraph final {
public:
    using Align=proc::Alignment;
    explicit StoppedGraph(proc::Format spec):spec_(spec),align_(chain_) {}
    ~StoppedGraph() { (void)stop(); }
    StoppedGraph(const StoppedGraph&)=delete;
    StoppedGraph& operator=(const StoppedGraph&)=delete;

    proc::BuildStatus start(const scene::Scene& wanted,scene::Inventory inventory,StoppedFactory& factory,
                            bool confirmed=true) {
        expect(!chainEpoch_ && !ticket_.alignment,"graph must close before staging");
        const auto revision=++serial_;
        activeRevision_={session_,revision,revision,revision};
        const auto view=owner(inventory);
        proc::Grant grant{revision,activeRevision_,spec_,wanted.slots,
            confirmed?proc::Consent::confirmedExactConfiguration:proc::Consent::unspecified};
        auto staged=chain_.prepare(wanted,view,grant,factory);
        if (!staged.status()) return staged.status();
        const auto review=staged.latency();
        expect(review.has_value(),"missing prepared delay");
        chainEpoch_=chain_.publish(staged,wanted,view);
        expect(chainEpoch_!=0,"failed approved graph publication");
        const auto armed=align_.prepare({revision,chainEpoch_,spec_,0,proc::Alignment::maxDryFrames,
            *review,CloseReceipt::closedAndDrained,scene::Activity::idle,scene::Activity::idle});
        expect(bool(armed),"cannot link approved graph to the offline pair");
        ticket_=armed.ticket;
        return {};
    }
    [[nodiscard]] bool stop() noexcept {
        if (ticket_.alignment) {
            if (!align_.revoke(ticket_.alignment) ||
                !align_.retire(ticket_,CloseReceipt::closedAndDrained)) return false;
            ticket_={};
        }
        if (chainEpoch_) {
            if (!chain_.revoke(chainEpoch_) ||
                !chain_.retire({session_,chainEpoch_,CloseReceipt::closedAndDrained})) return false;
            chainEpoch_=0;
        }
        return true;
    }
    Align::Block render(std::uint64_t first,LocalBuffers& b) {
        return render(ticket_,first,b);
    }
    Align::Block render(Align::Ticket ticket,std::uint64_t first,LocalBuffers& b) {
        return align_.process(ticket,first,b.input(spec_.frames),b.output(spec_.frames));
    }
    Align::Ticket ticket() const noexcept {return ticket_;}
    std::optional<Align::Report> report(Align::Ticket ticket) const noexcept {return align_.internalReport(ticket);}
    std::optional<scene::Scene> capture(const scene::Scene& original,scene::Inventory inventory) {
        if (!ticket_.alignment || !chainEpoch_) return {};
        align_.revoke(ticket_.alignment);
        chain_.revoke(chainEpoch_);
        return chain_.captureClosed({session_,chainEpoch_,CloseReceipt::closedAndDrained},
                                    original,owner(inventory));
    }
private:
    proc::OwnerView owner(scene::Inventory inventory) const noexcept {
        // A lab receipt is valid only because the only renderer is the current
        // stopped thread, synchronously. No device/listener can outlive a block.
        return {activeRevision_,inventory,scene::Activity::idle,scene::Activity::idle,CloseReceipt::closedAndDrained};
    }
    static constexpr Id session_=1;
    proc::Format spec_;
    proc::Chain chain_{proc::Enablement::isolatedExplicitSession};
    Align align_;
    proc::Revision activeRevision_{};
    Align::Ticket ticket_{};
    Id serial_{},chainEpoch_{};
};

float impulse(unsigned channel,std::uint64_t frame) {
    if (!channel) return frame==3?.21f:frame==278?-.13f:0.f;
    return frame==17?-.19f:frame==519?.08f:0.f;
}
void inputFor(LocalBuffers& b,proc::Format format,std::uint64_t frame) {
    for (unsigned ch=0;ch<2;++ch)
        for (unsigned i=0;i<format.frames;++i) b.source[ch][i]=impulse(ch,frame+i);
}
using Golden=std::vector<std::array<float,2>>;
Golden ownReference(Host& host,const Approval& approved,const Slot::Saved& state,
                    proc::Format format,unsigned count) {
    auto slot=host.add(approved.bundle,approved.key,format.rate,static_cast<int>(format.frames));
    expect(slot && slot->restore(state) && slot->prepare(format.rate,static_cast<int>(format.frames)),
           "fresh actual VST3 reference");
    juce::AudioBuffer<float> block(2,static_cast<int>(format.frames));
    Golden result;
    bool nativeChanged=false;
    for (unsigned n=0;n<count;++n) {
        for (unsigned i=0;i<format.frames;++i)
            for (unsigned ch=0;ch<2;++ch)
                block.setSample(static_cast<int>(ch),static_cast<int>(i),impulse(ch,n*format.frames+i));
        expect(slot->render(block,false)==Render::processed,"standalone own reference render");
        for (unsigned i=0;i<format.frames;++i) {
            std::array<float,2> row{};
            for (unsigned ch=0;ch<2;++ch) {
                row[ch]=block.getSample(static_cast<int>(ch),static_cast<int>(i));
                nativeChanged|=std::abs(row[ch]-impulse(ch,n*format.frames+i))>1e-4f;
            }
            result.push_back(row);
        }
    }
    expect(nativeChanged && slot->latency()==0,"this approved EQ must actually process and report zero");
    return result;
}

void graphRegression(Host& host,const Approval& approved,unsigned rate,unsigned frames) {
    constexpr unsigned blocks=8,reportChangeAt=5;
    const proc::Format spec{rate,frames};
    auto seed=host.add(approved.bundle,approved.key,rate,static_cast<int>(frames));
    expect(seed && seed->prepare(rate,static_cast<int>(frames)) && seed->setTestEq(true),"native owner seed");
    juce::AudioBuffer<float> zeros(2,static_cast<int>(frames));
    zeros.clear();
    expect(seed->render(zeros,false)==Render::processed,"flush actual EQ parameter before capture");
    const auto released=seed->capture();
    expect(released.has_value(),"local native provenance snapshot");
    seed.reset();

    const auto key=exactSceneKey(approved.key);
    const std::array<scene::Candidate,2> inventory{{{key,true},{probeIdentity(),true}}};
    const auto witness=released->opaque();
    auto otherBuild=key;
    otherBuild.sha256[0]^=1;
    auto otherClass=key;
    otherClass.uid[0]^=1;
    expect(voxgleam::lab::matchesCapturedState(key,key,witness,witness) &&
           !voxgleam::lab::matchesCapturedState(key,otherBuild,witness,witness) &&
           !voxgleam::lab::matchesCapturedState(key,otherClass,witness,witness),
           "same opaque bytes must not authorize a different class/build");
    scene::Scene withWet;
    withWet.slots[0]=scene::Insert{key,false,scene::Bytes(witness.begin(),witness.end())};
    withWet.slots[1]=scene::Insert{probeIdentity(),false,{}};
    StoppedFactory factory(host,approved,spec,*released);
    const auto reference=ownReference(host,approved,*released,spec,blocks);
    auto graph=std::make_unique<StoppedGraph>(spec);

    // The scene can represent bytes but cannot authorize their delivery to the
    // native parser. Failure must happen before ANY instance factory runs.
    expect(graph->start(withWet,inventory,factory,false).error==proc::BuildError::notConfirmed,
           "unconfirmed scene loaded");
    auto tampered=withWet;
    tampered.slots[0]->state.front()^=0x01;
    expect(graph->start(tampered,inventory,factory).error==proc::BuildError::stateNotApproved &&
           factory.factoryCalls==0,"unproven state made a factory call");

    LocalBuffers b;
    auto verify=[&](unsigned delay,bool native) {
        for (unsigned n=0;n<blocks;++n) {
            const unsigned first=n*frames;
            inputFor(b,spec,first);
            const auto r=graph->render(first,b);
            const unsigned warm=first<delay?std::min(frames,delay-first):0;
            expect(r.outputWritable && r.leadingUnpairedFrames==warm &&
                   r.result==(warm?proc::Alignment::Result::priming:proc::Alignment::Result::aligned),
                   "alignment startup status/frames");
            for (unsigned i=0;i<frames;++i) {
                const auto t=first+i;
                for (unsigned ch=0;ch<2;++ch) {
                    const float dry=t<delay?0.f:impulse(ch,t-delay);
                    const float wet=t<delay?0.f:native?reference[t-delay][ch]:dry;
                    expect(b.source[ch][i]==impulse(ch,t),"raw synthetic source mutated");
                    expect(b.dry[ch][i]==dry,"dry reference not aligned to exact sample");
                    if (native) expect(std::abs(b.wet[ch][i]-wet)<2e-6f,"wet differs from delayed actual EQ reference");
                    else expect(b.wet[ch][i]==wet,"explicit bypass did not preserve dry exactly");
                }
            }
        }
    };
    const auto ready=graph->start(withWet,inventory,factory);
    expect(bool(ready),"start actual stopped VST3 plus independent synthetic latency");
    const auto old=graph->ticket();
    const auto real=graph->report(old);
    expect(real && real->addedToDryFrames==probeDelay && real->reportedByChain.slot[0].reported==0 &&
           real->reportedByChain.slot[1].reported==probeDelay,"own and synthetic latency provenance");
    verify(probeDelay,true);
    const auto saved=graph->capture(withWet,inventory);
    expect(saved && saved->slots[0] && !saved->slots[0]->state.empty(),"owner-only graph state capture");
    expect(!graph->report(old),"revoked graph still reports latency");
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");

    auto bypassEq=withWet;
    bypassEq.slots[0]->bypass=true; // same sum nevertheless requires fresh epochs
    expect(bool(graph->start(bypassEq,inventory,factory)),"prepare slot bypass under fresh graph");
    const auto next=graph->ticket();
    expect(next.alignment!=old.alignment && next.route!=old.route && next.chain!=old.chain,
           "bypass reused native/chain identity");
    inputFor(b,spec,0);
    b.markOutputs();
    const auto stale=graph->render(old,0,b);
    expect(stale.result==proc::Alignment::Result::stale && b.quiet(frames) &&
           !graph->report(old),"previous graph returned audible data or latency");
    verify(probeDelay,false);
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");

    auto noProbe=withWet;
    noProbe.slots[1]->bypass=true;
    expect(bool(graph->start(noProbe,inventory,factory)),"prepare actual zero-delay JUCE graph");
    const auto zero=graph->report(graph->ticket());
    expect(zero && zero->addedToDryFrames==0 &&
           zero->reportedByChain.slot[1].reported==probeDelay &&
           zero->reportedByChain.slot[1].contribution==0,"bypassed synthetic delay leaked into total");
    verify(0,true);
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");

    auto allDry=noProbe;
    allDry.slots[0]->bypass=true;
    expect(bool(graph->start(allDry,inventory,factory)),"all-bypassed graph");
    verify(0,false);
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");

    StoppedFactory changes(host,approved,spec,*released,reportChangeAt);
    expect(bool(graph->start(withWet,inventory,changes)),"prepare changing synthetic latency witness");
    const auto faulting=graph->ticket();
    // Guarantee a new nonzero impulse would reach the wet stage in the
    // rejected block at either block size; do not test a naturally silent tail.
    const auto beforeFailure=reportChangeAt*frames-probeDelay+7;
    for (unsigned n=0;n<reportChangeAt;++n) {
        const auto first=n*frames;
        inputFor(b,spec,first);
        if (first<=beforeFailure && beforeFailure<first+frames)
            b.source[0][beforeFailure-first]=.2f;
        const auto r=graph->render(first,b);
        expect(r.result==proc::Alignment::Result::priming || r.result==proc::Alignment::Result::aligned,
               "stable latency block failed before report change");
    }
    inputFor(b,spec,reportChangeAt*frames);
    b.markOutputs();
    const auto rejected=graph->render(reportChangeAt*frames,b);
    expect(rejected.result==proc::Alignment::Result::latencyChanged && rejected.rejectedSlot==1 &&
           b.quiet(frames) && !graph->report(faulting),"changed slot latency leaked a stale pair/report");
    inputFor(b,spec,(reportChangeAt+1)*frames);
    b.markOutputs();
    expect(graph->render((reportChangeAt+1)*frames,b).result==proc::Alignment::Result::revoked &&
           b.quiet(frames),"faulted graph silently accepted a later block");
    expect(!graph->capture(withWet,inventory),"captured state from a faulted graph");
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");

    expect(bool(graph->start(withWet,inventory,factory)),"explicit new graph after report fault");
    verify(probeDelay,true);
    inputFor(b,spec,(blocks+1)*frames); // one whole missing source block
    b.markOutputs();
    expect(graph->render((blocks+1)*frames,b).result==proc::Alignment::Result::discontinuity &&
           b.quiet(frames),"discontinuous frame replayed old alignment history");
    expect(graph->stop(),"stopped graph must revoke and retire exact owners");
    std::cout<<"PASS stopped own VST3 -> serial graph / dry-wet alignment "<<rate<<" Hz / "<<frames
             <<": native reported 0, synthetic delay "<<probeDelay
             <<"; bypass generations, exact dry reference, latency-change silence, local state proof\n";
}

}

int main(int argc,char**) try {
    expect(argc==1,"this developer fixture does not accept runtime plug-in paths");
#if defined(VG_OWN_VST3_WIN_FIXTURE)
    expect(win::restrictProcessLoader(),"native Windows x64 and the isolated DLL lookup policy are required");
#endif
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto receipt=fixedApproval();
#if defined(VG_OWN_VST3_MAC_FIXTURE)
    expect(!ownMacHelper(receipt.scanner.parent_path()/"unbound-factory"),
           "unbound helper path was approved");
    std::string changedHelper(vgLabBuild::scannerSha256);
    changedHelper[0]=changedHelper[0]=='0'?'1':'0';
    expect(!voxgleam::lab::mac::fixedFile(receipt.scanner,vgLabBuild::scannerBytes,changedHelper),
           "modified helper fingerprint was approved");
#elif defined(VG_OWN_VST3_WIN_FIXTURE)
    expect(win::fixedWorker(receipt.scanner,vgWinLabBuild::scannerSha256) &&
           !win::fixedWorker(receipt.scanner.parent_path()/L"unbound-factory.exe",vgWinLabBuild::scannerSha256) &&
           !win::fixedWorker(receipt.scanner,std::string(64,'0')) &&
           !win::fixedBundle(receipt.bundle/win::imageRelative),
           "wrong helper path/hash or a loose PE was approved");
#endif
    expect(approvedFiles(receipt,receipt.bundle,receipt.key),"owned fixture doesn't match fixed receipt");
    auto alternate=receipt.key;
    alternate.uid[0]^=1;
    expect(!approvedFiles(receipt,receipt.bundle,alternate),"different full UID approved");
    alternate=receipt.key;
    alternate.binarySha256.assign(64,'0');
    expect(!approvedFiles(receipt,receipt.bundle,alternate),"different binary fingerprint approved");
    auto mismatched=receipt;
    mismatched.sha256[1].assign(64,'0');
    expect(!approvedFiles(mismatched,receipt.bundle,receipt.key),"unexpected package metadata approved");
#if defined(VG_OWN_VST3_WIN_FIXTURE)
    mismatched=receipt;
    mismatched.relativeFiles[0]=fs::path(L"Contents\\wrong-win\\VoxGleam.vst3");
    expect(!approvedFiles(mismatched,receipt.bundle,receipt.key),"unexpected PE layout approved");
#endif
    mismatched=receipt;
    mismatched.sha256[0].assign(64,'0');
    mismatched.key.binarySha256=mismatched.sha256[0];
    expect(!approvedFiles(mismatched,receipt.bundle,mismatched.key),"receipt failed to hash the actual module");
    expect(!approvedFiles(receipt,receipt.bundle.parent_path()/"foreign.vst3",receipt.key),
           "unexpected module path was approved");
    Host host(receipt);
    expect(!host.add(receipt.bundle,alternate,48000,128),"host instantiated mismatched fingerprint");
    for (auto rate:{44100u,48000u}) for (auto block:{128u,256u}) {
        exercise(host,receipt,rate,static_cast<int>(block));
        graphRegression(host,receipt,rate,block);
    }
    std::cout<<"PASS exact approved local fixture -> isolated full UID -> JUCE VST3 -> dry/processed/muted + state restore\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<"FAIL "<<error.what()<<'\n';
    return 1;
}

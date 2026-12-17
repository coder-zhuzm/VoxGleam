// Included only by the opt-in standalone Mac lifecycle proof. No product path.
namespace mpWire=vg::mp3wire;
namespace mpCandidate=voxgleam::desktop::apple_mp3_candidate;
namespace mpDetail=mpCandidate::detail;
namespace localFile=voxgleam::desktop::apple_preview_detail;

struct SealedAudio {
    const char* name;
    unsigned size;
    std::string_view sha;
    mpWire::Media media;
};
constexpr SealedAudio monoSeal{"mono-cbr.mp3",8777,
    "02a39307c86efe19df38e417efb4f56acba23d7e43e8bb599730222b0b8d51b4",{44100,1,24192}};
constexpr SealedAudio stereoSeal{"stereo-vbr.mp3",4585,
    "ab033637e4c31343e4a63babb5c6b1b99798e242e543e7c844382d66bacdd637",{48000,2,25344}};
// Do not accept caller input. The third file is accepted at the synthetic
// snapshot boundary solely to prove the child rejects it before codec use.
constexpr SealedAudio fakeSignature{"wrong-magic.mp3",8777,
    "18d2a68dc0a5f7df749629aef3f45f3b663df731737fd95b62bb2f4762f40e25",{}};

bool sealedBytes(const SealedAudio& seal,std::span<const std::uint8_t> bytes) {
    if (bytes.size()!=seal.size || seal.sha.size()!=64) return false;
    std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> digest{};
    if (!::CC_SHA256(bytes.data(),static_cast<CC_LONG>(bytes.size()),digest.data())) return false;
    constexpr char hex[]="0123456789abcdef";
    for (std::size_t i=0;i<digest.size();++i)
        if (hex[digest[i]>>4]!=seal.sha[i*2] || hex[digest[i]&15]!=seal.sha[i*2+1]) return false;
    return true;
}

struct Snapshot {
    const SealedAudio& seal;
    const std::filesystem::path path;
    localFile::LocalFile verifier;
    std::vector<std::uint8_t> bytes;
    Snapshot(const std::filesystem::path& input,const SealedAudio& member) : seal(member),path(input/member.name) {
        localFile::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
        verifier.open(path);
        require(verifier.initial.st_uid==::geteuid() && verifier.initial.st_nlink==1 &&
                (verifier.initial.st_mode&07777)==0600 && verifier.size()==seal.size,
                "synthetic snapshot must be an owned sealed fixture file");
        const mpDetail::Deadline limit(std::stop_token{});
        bytes=mpDetail::snapshot(verifier,limit);
        verify();
        require(sealedBytes(seal,bytes),"synthetic snapshot checksum mismatch");
    }
    void verify() const {
        localFile::ThreadPolicy noDownload(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES,IOPOL_MATERIALIZE_DATALESS_FILES_OFF);
        verifier.unchanged(path);
    }
};

bool readBytes(int fd,std::span<std::uint8_t> out) {
    while (!out.empty()) {
        const auto n=::read(fd,out.data(),out.size());
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        out=out.subspan(static_cast<std::size_t>(n));
    }
    return true;
}
bool exactlyAtEof(int fd) {
    std::uint8_t extra{};
    for (;;) {
        const auto n=::read(fd,&extra,1);
        if (n<0 && errno==EINTR) continue;
        return n==0;
    }
}

[[noreturn]] void mp3Worker() {
    const struct rlimit noCore{0,0};
    require(::setrlimit(RLIMIT_CORE,&noCore)==0 && verifyWorkerDescriptors(),"bad proof socket table");
    verifySelfInWorker();
    mpWire::Request raw{};
    require(readBytes(childIn,raw),"short MP3 header");
    const auto request=mpWire::readRequest(raw);
    require(request && request->bytes<=std::max(monoSeal.size,stereoSeal.size),"unsupported fixture payload size");
    std::vector<std::uint8_t> bytes(request->bytes);
    require(readBytes(childIn,bytes) && exactlyAtEof(childIn),"wrong snapshot length");
    const bool accepts=sealedBytes(monoSeal,bytes) || sealedBytes(stereoSeal,bytes);
    require(accepts || sealedBytes(fakeSignature,bytes),"not a sealed synthetic fixture");
    const mpDetail::Deadline limit(std::stop_token{});
    const auto inspected=mpDetail::inspect(bytes,limit.stop());
    if (!inspected || !mpDetail::coherent(bytes,*inspected.layout)) ::_exit(51); // no native codec
    require(accepts,"unexpected frame-probe success");
    const auto& l=*inspected.layout;
    voxgleam::rack::BackingPreview preview{};
    mpDetail::convert(bytes,l,limit,preview); // Apple software codec, only in this child.
    const auto response=mpWire::encode(request->mode==mpWire::Mode::staleAfterDecode?
        request->ticket-1:request->ticket,{{l.rate,l.channels,l.nominalPcmFrames},preview.left,preview.right});
    if (request->mode==mpWire::Mode::stallAfterDecode) {
        require(writeReply(std::span(response).first(8)),"could not mark decoder finished");
        for (;;) ::pause(); // deliberate stall after real decode, not a forced Apple codec hang
    }
    ::_exit(writeReply(response)?0:52);
}

struct MpReceipt {
    Outcome outcome{Outcome::ioError};
    std::uint64_t ticket{};
    std::optional<mpWire::Wave> wave;
    const Snapshot* source{}; // parent-side witness; never serialized by the child
    pid_t pid=-1;
    bool reaped{};
    int status{};
};

class PreviewOwner {
public:
    std::uint64_t next() noexcept { return generation_.fetch_add(1)+1; }
    bool current(std::uint64_t ticket) const noexcept { return ticket && generation_.load()==ticket; }
    [[nodiscard]] const std::shared_ptr<const mpWire::Wave>& saved() const noexcept { return old_; }
    bool publish(const MpReceipt& r,const Snapshot& snapshot) {
        if (!current(r.ticket) || r.outcome!=Outcome::ok || !r.reaped || !r.wave ||
            r.source!=&snapshot || r.wave->media!=snapshot.seal.media) return false;
        try { snapshot.verify(); }
        catch (...) { return false; }
        if (!current(r.ticket)) return false;
        old_=std::make_shared<const mpWire::Wave>(*r.wave);
        return true;
    }
private:
    std::atomic<std::uint64_t> generation_{};
    std::shared_ptr<const mpWire::Wave> old_; // only accessed/changed by the preview owner
};

std::array<Fd,2> socketChannel() {
    int raw[2]{};
    require(::socketpair(AF_UNIX,SOCK_STREAM,0,raw)==0,"could not create proof socketpair");
    std::array<Fd,2> sockets{Fd(raw[0]),Fd(raw[1])}; // [0] reads; [1] writes
    const int noSig=1;
    for (const auto& fd:sockets)
        require(::fcntl(fd.id,F_SETFD,FD_CLOEXEC)==0 &&
                ::setsockopt(fd.id,SOL_SOCKET,SO_NOSIGPIPE,&noSig,sizeof(noSig))==0,"bad proof socket flags");
    // One half-close already leaves [0] reading from [1]. Darwin need
    // not accept a redundant SHUT_RD on the paired endpoint afterwards.
    if (::shutdown(sockets[0].id,SHUT_WR)!=0)
        throw std::runtime_error(std::string("could not half-close read side: ")+std::strerror(errno));
    return sockets;
}

MpReceipt superviseMp3(const PreviewOwner& owner,std::uint64_t ticket,const Snapshot& snapshot,
        mpWire::Mode mode,std::chrono::milliseconds budget,std::atomic<std::size_t>& receivedByWorker,
        std::stop_token stop) {
    MpReceipt receipt; receipt.ticket=ticket; receipt.source=&snapshot;
    const auto deadline=Clock::now()+budget;
    const auto cancelled=[&] { return stop.stop_requested() || !owner.current(ticket); };
    const auto early=[&](Outcome why) { receipt.outcome=why; return receipt; };
    if (cancelled()) return early(Outcome::cancelled);
    snapshot.verify();
    const auto header=mpWire::request({ticket,static_cast<unsigned>(snapshot.bytes.size()),mode});
    auto input=socketChannel(),output=socketChannel();
    nonblocking(input[1]); nonblocking(output[0]);
    const TrustedImage image;
    if (cancelled()) return early(Outcome::cancelled);
    if (Clock::now()>=deadline) return early(Outcome::timeout);
    Child<> child(spawnProofChild(image,input[0],output[1]));
    receipt.pid=child.id();
    input[0].reset(); output[1].reset();
    image.confirm();
    require(kernelExecutablePath(child.id())==image.path().native(),"unexpected MP3 helper image");
    std::array<std::uint8_t,mpWire::replyBytes+1> response{};
    bool outputEnd=false,completed=false;
    std::size_t sent=0,received=0;
    for (;;) {
        if (cancelled()) { receipt.outcome=Outcome::cancelled; break; }
        const auto now=Clock::now();
        if (now>=deadline) { receipt.outcome=Outcome::timeout; break; }
        if (outputEnd && child.exited()) { completed=true; break; }
        const auto remaining=std::chrono::ceil<std::chrono::milliseconds>(deadline-now);
        std::array<struct pollfd,2> polled{{{input[1].id,POLLOUT,0},{outputEnd?-1:output[0].id,POLLIN,0}}};
        const auto ready=::poll(polled.data(),polled.size(),static_cast<int>(std::min(remaining,10ms).count()));
        if (ready<0) { if (errno==EINTR) continue; break; }
        if ((polled[0].revents|polled[1].revents)&POLLNVAL) break;
        if (input[1].id>=0 && (polled[0].revents&(POLLOUT|POLLHUP|POLLERR))) {
            const auto pending=sent<header.size()?std::span<const std::uint8_t>(header).subspan(sent):
                std::span<const std::uint8_t>(snapshot.bytes).subspan(sent-header.size());
            const auto n=::write(input[1].id,pending.data(),pending.size());
            if (n>0) sent+=static_cast<std::size_t>(n);
            else if (n==0 || (errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK)) break;
            if (sent==header.size()+snapshot.bytes.size()) input[1].reset();
        }
        if (!outputEnd && (polled[1].revents&(POLLIN|POLLHUP|POLLERR))) {
            const auto n=::read(output[0].id,response.data()+received,response.size()-received);
            if (n>0) {
                received+=static_cast<std::size_t>(n);
                receivedByWorker.store(received,std::memory_order_release);
                if (received>mpWire::replyBytes) { receipt.outcome=Outcome::oversize; break; }
            } else if (n==0) outputEnd=true;
            else if (errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK) break;
        }
    }
    receipt.reaped=child.finish(!completed);
    receipt.status=child.status();
    if (!receipt.reaped) receipt.outcome=Outcome::ioError;
    else if (completed) {
        if (cancelled()) receipt.outcome=Outcome::cancelled;
        else if (Clock::now()>=deadline) receipt.outcome=Outcome::timeout;
        else if (!WIFEXITED(receipt.status) || WEXITSTATUS(receipt.status)!=0) receipt.outcome=Outcome::childFailed;
        else if (received!=mpWire::replyBytes || sent!=header.size()+snapshot.bytes.size()) receipt.outcome=Outcome::shortReply;
        else {
            receipt.wave=mpWire::decode(std::span(response).first(received),ticket,snapshot.seal.media);
            receipt.outcome=receipt.wave?Outcome::ok:Outcome::badReply;
        }
    }
    return receipt;
}

struct MpJob {
    std::atomic<std::size_t> observed{};
    std::promise<MpReceipt> promise;
    std::future<MpReceipt> done=promise.get_future();
    std::jthread thread;
    MpJob(const PreviewOwner& owner,std::uint64_t ticket,const Snapshot& snapshot,
          mpWire::Mode mode,std::chrono::milliseconds budget)
        :thread([&,ticket,mode,budget](std::stop_token stop) {
            try { promise.set_value(superviseMp3(owner,ticket,snapshot,mode,budget,observed,stop)); }
            catch (...) { promise.set_exception(std::current_exception()); }
        }) {}
    MpReceipt take() {
        const auto result=done.get();
        require(result.pid>0 && result.reaped,"expected one direct proof child reaped");
        int status{};
        require(::waitpid(result.pid,&status,WNOHANG)==-1 && errno==ECHILD,"helper still waitable");
        return result;
    }
};

int mp3Composition() {
    struct sigaction inherited{},pipeBefore{};
    require(::sigaction(SIGCHLD,nullptr,&inherited)==0 && inherited.sa_handler==SIG_DFL &&
        !(inherited.sa_flags&SA_NOCLDWAIT),"need a naturally waitable sole-owner standalone proof process");
    require(::sigaction(SIGPIPE,nullptr,&pipeBefore)==0,"could not record inherited pipe disposition");
    const TrustedImage image;
    const auto input=image.path().parent_path()/"input";
    struct stat folder{};
    require(::fstatat(AT_FDCWD,input.c_str(),&folder,AT_SYMLINK_NOFOLLOW_ANY)==0 &&
            S_ISDIR(folder.st_mode) && folder.st_uid==::geteuid() && (folder.st_mode&07777)==0700,
            "expected fixed owner-private synthetic input folder");
    Snapshot mono(input,monoSeal), stereo(input,stereoSeal), bad(input,fakeSignature);
    PreviewOwner owner;
    const auto run=[&](Snapshot& file,mpWire::Mode mode=mpWire::Mode::decode,
                       std::chrono::milliseconds budget=4s) {
        MpJob job(owner,owner.next(),file,mode,budget);
        return job.take();
    };
    {
        const auto first=run(mono);
        Snapshot otherCapture(input,monoSeal);
        require(!owner.publish(first,otherCapture),"result must remain bound to its exact parent snapshot");
        require(owner.publish(first,mono) && owner.saved()->media==monoSeal.media &&
            std::any_of(owner.saved()->left.begin(),owner.saved()->left.end(),[](const auto& e){return e.high>.01f;}),
            "child did not generate the sealed mono waveform");
        std::puts("PASS native 44.1 kHz mono CBR waveform; 24192 frames");
    }
    const auto prior=owner.saved();
    {
        const auto rejected=run(bad);
        require(rejected.outcome==Outcome::childFailed && WIFEXITED(rejected.status) &&
            WEXITSTATUS(rejected.status)==51 && !owner.publish(rejected,bad) && owner.saved()==prior,
            "bad signature reached codec or displaced retained preview");
        const auto late=run(stereo,mpWire::Mode::staleAfterDecode);
        require(late.outcome==Outcome::badReply && !owner.publish(late,stereo) && owner.saved()==prior,
            "wrong worker ticket displaced retained preview");
        const auto superseded=run(stereo);
        require(superseded.outcome==Outcome::ok,"good completion unavailable");
        (void)owner.next(); // e.g. a leave or picker change just before UI dispatch
        require(!owner.publish(superseded,stereo) && owner.saved()==prior,"superseded completion displaced prior");
        std::puts("PASS bad signature and stale/in-flight replacement cannot change the retained preview");
    }
    {
        MpJob job(owner,owner.next(),stereo,mpWire::Mode::stallAfterDecode,4s);
        const auto until=Clock::now()+2s;
        while (!job.observed.load(std::memory_order_acquire) && Clock::now()<until) std::this_thread::sleep_for(2ms);
        require(job.observed.load(std::memory_order_acquire)==8,"did not observe native decode marker before cancellation");
        (void)owner.next(); job.thread.request_stop();
        const auto stopped=job.take();
        require(stopped.outcome==Outcome::cancelled && WIFSIGNALED(stopped.status) &&
            WTERMSIG(stopped.status)==SIGKILL && !owner.publish(stopped,stereo) && owner.saved()==prior,
            "cancel after decode did not reap or displaced retained preview");
        MpJob timeout(owner,owner.next(),stereo,mpWire::Mode::stallAfterDecode,1500ms);
        const auto expired=timeout.take();
        require(timeout.observed.load(std::memory_order_acquire)==8 && expired.outcome==Outcome::timeout &&
            WIFSIGNALED(expired.status) && WTERMSIG(expired.status)==SIGKILL &&
            !owner.publish(expired,stereo) && owner.saved()==prior,"deadline did not reap post-decode stall");
        std::puts("PASS post-decode cancel and timeout reap the direct helper, no wave replacement");
    }
    {
        const auto latest=run(stereo);
        require(owner.publish(latest,stereo) && owner.saved()!=prior && owner.saved()->media==stereoSeal.media,
            "current validated stereo waveform failed to replace mono preview");
        const auto& wave=*owner.saved();
        bool distinct=false;
        for (std::size_t i=0;i<wave.left.size();++i)
            if (std::abs(wave.left[i].high-wave.right[i].high)>.03f) distinct=true;
        require(distinct,"stereo channel envelopes became copies");
        std::puts("PASS native 48 kHz stereo VBR waveform; 25344 frames, two distinct channels");
    }
    {
        const auto latest=run(stereo);
        require(latest.outcome==Outcome::ok,"exact source case did not complete");
        const auto kept=owner.saved();
        const auto renamed=input/"sealed-stereo.mp3";
        require(::rename(stereo.path.c_str(),renamed.c_str())==0,"could not move the synthetic source");
        const bool displaced=owner.publish(latest,stereo); // after successful worker, before actual preview store
        require(::rename(renamed.c_str(),stereo.path.c_str())==0,"could not restore synthetic path");
        require(!displaced && owner.saved()==kept,"source replacement did not prevent publish");
        std::puts("PASS source identity rechecked after success and before publication");
    }
    struct sigaction afterChild{},afterPipe{};
    require(::sigaction(SIGCHLD,nullptr,&afterChild)==0 && ::sigaction(SIGPIPE,nullptr,&afterPipe)==0 &&
            afterChild.sa_handler==inherited.sa_handler && afterChild.sa_flags==inherited.sa_flags &&
            afterPipe.sa_handler==pipeBefore.sa_handler && afterPipe.sa_flags==pipeBefore.sa_flags,
            "proof changed parent signal policy");
    std::puts("PASS bounded immutable snapshot/validated envelope only; no device or runtime signal policy change");
    return 0;
}

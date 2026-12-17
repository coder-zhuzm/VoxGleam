// Developer-only end-to-end fixture. The companion runner compiles exact sibling binaries
// from this checkout and stages sealed synthetic tones in a fresh private directory.
// No product launcher, arbitrary helper argument, user MP3, UI, or audio device.
#include "apps/desktop/mac_mp3_nonblocking_channel.hpp"
#include "apps/desktop/mac_mp3_owned_child.hpp"
#include "apps/desktop/mac_mp3_parent_snapshot.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <spawn.h>
#include <stdexcept>
#include <sys/stat.h>
#include <thread>
#include <utility>

#ifndef VG_TEST_PRIVATE_DIR
#error "Use the sealed-fixture runner to supply its owner-private temporary build directory"
#endif

namespace fs = std::filesystem;
namespace d = voxgleam::desktop;
namespace w = voxgleam::rack::mp3_worker;
namespace s = w::supervisor;
using namespace std::chrono_literals;

namespace {
void need(bool x, const char* label) {
    if (!x) throw std::runtime_error(label);
}

struct FD {
    explicit FD(int value) noexcept : fd(value) {}
    FD(const FD&) = delete;
    FD& operator=(const FD&) = delete;
    ~FD() { if (fd >= 0) ::close(fd); }
    int release() noexcept { return std::exchange(fd, -1); }
    int fd;
};
struct Actions {
    posix_spawn_file_actions_t value{};
    Actions() { need(::posix_spawn_file_actions_init(&value) == 0, "spawn actions"); }
    ~Actions() { ::posix_spawn_file_actions_destroy(&value); }
};
struct Attr {
    posix_spawnattr_t value{};
    Attr() { need(::posix_spawnattr_init(&value) == 0, "spawn attributes"); }
    ~Attr() { ::posix_spawnattr_destroy(&value); }
};

pid_t launch(int peer) {
    // No layout search or environment override; only this runner's build output.
    static char helper[] = VG_TEST_PRIVATE_DIR "/vg-mp3-decode-once";
    char* const args[]{helper, nullptr};
    char* const env[]{nullptr};
    need(peer > STDERR_FILENO && d::mac_mp3_child::defaultWaitPolicy(), "exclusive child wait policy");
    Actions acts;
    Attr attr;
    need(::posix_spawnattr_setflags(&attr.value, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0 &&
         ::posix_spawn_file_actions_adddup2(&acts.value, peer, STDIN_FILENO) == 0 &&
         ::posix_spawn_file_actions_adddup2(&acts.value, peer, STDOUT_FILENO) == 0 &&
         ::posix_spawn_file_actions_addclose(&acts.value, peer) == 0 &&
         ::posix_spawn_file_actions_addopen(&acts.value, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0,
         "restrict inherited descriptors");
    pid_t pid{};
    need(::posix_spawn(&pid, helper, &acts.value, &attr.value, args, env) == 0 && pid > 0, "launch fixed helper");
    return pid;
}

// Single-threaded exclusive wait owner. No SIGCHLD or SIGPIPE policy changes.
// cleanup() only initiates a stop; the fixture retains ownership and checks
// retirement afterwards. An independent runner deadline contains both processes.
struct Transport {
    d::mac_mp3_channel::Channel& ch;
    d::mac_mp3_child::OwnedChild child;
    w::Reply raw{};
    std::size_t received{};
    bool gotEOF{}, closed{}, reaped{};
    unsigned cleanups{};
    s::Child onStop = s::Child::unknown;

    auto now() const noexcept { return ch.now(); }
    auto write(std::span<const std::uint8_t> v) noexcept {
        return ch.write(v.first(std::min<std::size_t>(v.size(), 307)));
    }
    auto read(std::span<std::uint8_t> v) noexcept {
        const auto m = ch.read(v.first(std::min<std::size_t>(v.size(), 131)));
        if (m.flow == s::Flow::progress) {
            if (m.count > v.size() || m.count > raw.size() - received) return s::Move{s::Flow::broken};
            std::memcpy(raw.data() + received, v.data(), m.count);
            received += m.count;
        } else if (m.flow == s::Flow::eof) gotEOF = true;
        return m;
    }
    bool closeInput() noexcept { return closed = ch.closeInput(); }
    auto observe() noexcept {
        const auto r = child.observe();
        if (r == s::Child::successReaped) reaped = true;
        return r;
    }
    void cleanup() noexcept { ++cleanups; onStop = child.requestStop(); }
    void waitUntil(std::chrono::steady_clock::time_point limit, std::stop_token stop) noexcept {
        ch.waitUntil(limit, stop);
    }
    void finishCleanup() {
        if (!cleanups) return;
        const auto limit = now() + 2s;
        while ((onStop == s::Child::running || onStop == s::Child::unknown) && now() < limit) {
            std::this_thread::sleep_for(2ms);
            onStop = child.observe();
        }
        need(onStop == s::Child::successReaped || onStop == s::Child::failureReaped,
             "initiated cleanup must positively retire the exact child");
    }
};

enum class Case { live, stale, cancelled };

void run(const char* name, w::Media expected, std::uint64_t generation, Case which) {
    const auto picked = fs::path(VG_TEST_PRIVATE_DIR) / name;
    std::stop_source stop;
    auto snapshot = d::mp3_parent::PickedSnapshot::prepare(picked, generation, stop.get_token());
    need(snapshot && snapshot->expected() == expected, "parent probed exact synthetic source");
    int pair[2];
    need(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "AF_UNIX stream pair");
    FD parent(pair[0]), peer(pair[1]);
    d::mac_mp3_channel::Channel channel(parent.release());
    need(static_cast<bool>(channel), "nonblocking channel");
    const auto pid = launch(peer.fd);
    Transport io{channel, d::mac_mp3_child::OwnedChild(pid)};
    ::close(peer.release()); // No writer alias in parent may mask child EOF.
    if (which == Case::cancelled) stop.request_stop();
    const auto result = s::transact(io, snapshot->packet(), snapshot->bytes(), expected,
                                    io.now() + 5s, stop.get_token());
    io.finishCleanup();
    if (which == Case::cancelled) {
        need(result.outcome == s::Outcome::cancelled && !result.wave &&
             io.cleanups == 1 && io.received == 0 &&
             io.child.observe() == s::Child::noOwnership, "cancel before send and reap actual helper");
        return;
    }
    need(result.outcome == s::Outcome::ok && result.wave && result.wave->media == expected &&
         io.gotEOF && io.closed && io.reaped && io.cleanups == 0 && io.received == io.raw.size() &&
         io.child.requestStop() == s::Child::noOwnership, "exact reply, EOF and once-only clean reaping");
    // Accept the ORIGINAL received bytes, not a synthetic or re-encoded success.
    auto active = generation + (which == Case::stale ? 1 : 0);
    const auto live = [&] { return active; };
    auto preview = snapshot->accept(io.raw, live);
    if (which == Case::stale) {
        need(!preview, "good child reply cannot satisfy stale selection");
    } else {
        need(preview.has_value(), "original reply accepted by current snapshot");
        const auto same = [](const auto& a, const auto& b) { return a.low == b.low && a.high == b.high; };
        const auto audible = [](const auto& e) { return e.high - e.low > .001f; };
        need(std::equal(preview->left.begin(), preview->left.end(), result.wave->left.begin(), same) &&
             std::equal(preview->right.begin(), preview->right.end(), result.wave->right.begin(), same) &&
             std::any_of(preview->left.begin(), preview->left.end(), audible) &&
             std::any_of(preview->right.begin(), preview->right.end(), audible),
             "same nonzero native envelopes reach snapshot acceptance");
    }
    active = generation;
    need(!snapshot->accept(io.raw, live), "receipt cannot be replayed");
}
}

int main(int argc, char**) try {
    need(argc == 1, "no user arguments accepted");
    struct stat st{};
    need(::lstat(VG_TEST_PRIVATE_DIR, &st) == 0 && S_ISDIR(st.st_mode) &&
         st.st_uid == ::geteuid() && (st.st_mode & 0777) == 0700, "private fixture directory");
    constexpr auto first = UINT64_C(0x7912345600000001);
    run("mono-cbr.mp3", {44100, 1, 24192}, first, Case::live);
    run("stereo-vbr.mp3", {48000, 2, 25344}, first + 1, Case::live);
    run("mono-cbr.mp3", {44100, 1, 24192}, first + 2, Case::stale);
    run("mono-cbr.mp3", {44100, 1, 24192}, first + 3, Case::cancelled);
    std::puts("PASS fixed native helper + socket + supervisor + owned child + snapshot: mono, stereo, stale, cancel and one-shot receipt");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL fixture: %s\n", e.what());
    return 1;
}

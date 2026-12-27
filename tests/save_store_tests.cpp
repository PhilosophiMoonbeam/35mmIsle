#include "35mmisle/save_store.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__) && defined(ISLE_SAVE_STORE_TEST_LINK_WRAP)
#include <fcntl.h>
#include <poll.h>
#endif
#endif

#if defined(__linux__) && defined(ISLE_SAVE_STORE_TEST_LINK_WRAP)
extern "C" ssize_t __real_write(int fd, const void* bytes, std::size_t size);
extern "C" int __real_fsync(int fd);
extern "C" int __real_renameat(int from_fd, const char* from, int to_fd, const char* to);
#endif

namespace s = isle::save;
namespace fs = std::filesystem;
namespace {
int failures = 0;
void check(bool condition, std::string_view meaning) {
    if (!condition) { ++failures; std::cerr << "FAIL: " << meaning << '\n'; }
}
struct Profile {
    fs::path root;
    Profile() {
        static unsigned sequence = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt != 100; ++attempt) {
            auto candidate = fs::temp_directory_path() /
                ("35mmisle-save-store-" + std::to_string(stamp) + "-" + std::to_string(++sequence));
            if (fs::create_directory(candidate)) { root = std::move(candidate); break; }
        }
        if (root.empty()) throw std::runtime_error("cannot create private filesystem test profile");
    }
    ~Profile() { std::error_code ignored; fs::remove_all(root, ignored); }
};
void put32(std::vector<std::byte>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes[offset + i] = std::byte(value >> (24 - i * 8));
}
// Authored structural fixtures, not copied GAME data or a new-game initializer.
std::vector<std::byte> image(std::uint32_t time, std::byte fill = std::byte{0x3d}) {
    std::vector<std::byte> bytes(s::image_bytes, fill);
    constexpr unsigned char version[] = {0x48,0x41,0x4c,0x5f,0x53,0x4e,0x41,0x50,
                                         0x5f,0x56,0x31,0x2e,0x30,0x2d,0x31,0x00};
    for (std::size_t i = 0; i < sizeof(version); ++i) bytes[0x10 + i] = std::byte(version[i]);
    put32(bytes, 0x20, 0x6c); put32(bytes, 0x24, 0x180);
    put32(bytes, 0x28, 0xfba0); put32(bytes, 0x2c, 0x10a20);
    check(bool(s::seal_image(bytes, time)), "authored fixture seals with the public codec");
    return bytes;
}
s::ImageView view(const std::vector<std::byte>& bytes) {
    const auto decoded = s::inspect_image(bytes);
    check(bool(decoded), "fixture image passes public structural inspection");
    return decoded.image;
}
std::vector<std::byte> envelope(const std::vector<std::byte>& bytes, std::uint64_t generation) {
    s::EnvelopeHeader header{};
    check(s::encode_envelope_header(view(bytes), generation, header) == s::Error::none,
          "authored envelope header encodes");
    std::vector<std::byte> file(s::envelope_file_bytes);
    std::copy(header.begin(), header.end(), file.begin());
    std::copy(bytes.begin(), bytes.end(), file.begin() + s::envelope_header_bytes);
    return file;
}
void write_file(const fs::path& path, const std::vector<std::byte>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) throw std::runtime_error("cannot author test file");
}
std::vector<std::byte> read_file(const fs::path& path) {
    std::vector<std::byte> bytes(static_cast<std::size_t>(fs::file_size(path)));
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) throw std::runtime_error("cannot retain test file bytes");
    return bytes;
}
bool same_image(s::ImageView actual, const std::vector<std::byte>& expected) {
    return actual.bytes().size() == expected.size() &&
           std::equal(actual.bytes().begin(), actual.bytes().end(), expected.begin());
}

void arguments_and_missing() {
    Profile profile;
    check(!s::Store::open(fs::path("relative-profile")), "relative profile is rejected without creation");
    auto absent = s::Store::open(profile.root / "not-created");
    check(!absent && absent.error.phase == s::StorePhase::open_directory && absent.error.native_error != 0 &&
          !fs::exists(profile.root / "not-created"), "missing absolute directory is an error, never mkdir/new game");
    write_file(profile.root / "regular-file", {});
    auto not_directory = s::Store::open(profile.root / "regular-file");
    check(!not_directory && not_directory.error.phase == s::StorePhase::open_directory,
          "regular file cannot act as a profile directory");
    auto with_nul = profile.root.native();
    with_nul.push_back(fs::path::value_type{});
    with_nul += fs::path("ignored-suffix").native();
    auto nul = s::Store::open(fs::path(with_nul));
    check(!nul && nul.error.code == s::StoreErrc::invalid_argument, "embedded NUL path is not silently truncated");
    auto opened = s::Store::open(profile.root);
    check(opened && opened.load.state == s::LoadState::missing && opened.load.writable() &&
          !opened.load.snapshot && opened.load.slots[0].state == s::SlotState::missing &&
          opened.load.slots[1].state == s::SlotState::missing,
          "genuinely absent candidates load as Missing, with no manufactured snapshot");
    check(fs::exists(profile.root / "save.lock") && !fs::exists(profile.root / "save.a") &&
          !fs::exists(profile.root / "save.b"), "open creates only the stable lock, never published defaults");
    const auto invalid = opened.store.commit({}, 0);
    check(invalid.outcome == s::CommitOutcome::not_published && invalid.error.phase == s::StorePhase::preflight &&
          invalid.error.code == s::StoreErrc::codec && invalid.error.codec_error == s::Error::invalid_argument,
          "empty ImageView fails with the original codec error before creating a temp");
}

void generations_snapshots_and_moves() {
    Profile profile;
    // Includes non-ASCII and a non-BMP character on both platforms, without locale conversion.
    const auto directory = profile.root / fs::path(u8"profile-\u00e9-\u65e5-\U0001f4f7");
    fs::create_directory(directory);
    const auto first = image(7, std::byte{0x31});
    const auto second = image(8, std::byte{0x42});
    const auto third = image(9, std::byte{0x53});
    auto opened = s::Store::open(directory);
    check(bool(opened), "Unicode profile opens");
    if (!opened) return;
    auto competing = s::Store::open(directory);
    check(!competing && competing.error.code == s::StoreErrc::lock_busy &&
          competing.error.phase == s::StorePhase::acquire_lock && competing.error.native_error != 0,
          "second session is rejected by the stable lock before hydration");
    const auto stale_missing = opened.store.commit(view(first), 4);
    check(stale_missing.outcome == s::CommitOutcome::not_published &&
          stale_missing.error.code == s::StoreErrc::expected_generation && !fs::exists(directory / "save.a"),
          "missing-profile commit still requires expected generation zero");
    const auto committed = opened.store.commit(view(first), 0);
    check(committed.outcome == s::CommitOutcome::published && committed.generation == 1 && !committed.error,
          "first real commit publishes generation one only after OS acknowledgment");
#if defined(_WIN32)
    check(committed.durability == s::Durability::win32_acknowledged, "Windows success names only its Win32 boundary");
#else
    check(committed.durability == s::Durability::linux_file_and_directory_synced,
          "Linux success names file and directory fsync acknowledgment");
#endif
    const auto a1 = read_file(directory / "save.a");
    check(a1 == envelope(first, 1) && !fs::exists(directory / "save.b"), "first generation has exact envelope bytes in save.a");
    opened.store = {};
    auto loaded = s::Store::open(directory);
    check(loaded && loaded.load.state == s::LoadState::ready && loaded.load.snapshot.generation() == 1 &&
          same_image(loaded.load.snapshot.image(), first), "Unicode cold reopen recovers exact first payload");
    const auto retained = loaded.load.snapshot;
    s::Store moved = std::move(loaded.store);
    check(!loaded.store && moved, "Store move transfers the session, not its lock identity");
    check(!s::Store::open(directory), "moved session still excludes another opener");
    check(loaded.store.commit(view(first), 1).outcome == s::CommitOutcome::not_published,
          "moved-from Store cannot commit");
    const auto stale = moved.commit(view(second), 0);
    check(stale.outcome == s::CommitOutcome::not_published && stale.error.code == s::StoreErrc::expected_generation &&
          read_file(directory / "save.a") == a1, "stale expected generation cannot mutate the current slot");
    const auto two = moved.commit(view(second), 1);
    check(two.outcome == s::CommitOutcome::published && two.generation == 2 &&
          read_file(directory / "save.a") == a1 && read_file(directory / "save.b") == envelope(second, 2),
          "second commit targets absent inactive B and preserves current good A");
    const auto b2 = read_file(directory / "save.b");
    const auto three = moved.commit(view(third), 2);
    check(three.outcome == s::CommitOutcome::published && three.generation == 3 &&
          read_file(directory / "save.a") == envelope(third, 3) && read_file(directory / "save.b") == b2,
          "third commit replaces only older inactive A, preserving generation two");
    moved = {};
    auto newest = s::Store::open(directory);
    check(newest && newest.load.snapshot.generation() == 3 && same_image(newest.load.snapshot.image(), third),
          "cold reopen selects greatest valid generation and exact payload");
    check(retained.generation() == 1 && same_image(retained.image(), first),
          "immutable retained snapshot survives Store moves, close, and later publications");
    check(fs::exists(directory / "save.lock") && !fs::exists(directory / "HEAD"),
          "stable lock is retained; protocol does not invent a HEAD file");
}

void rejected_candidates_preserve_recovery() {
    const auto good_image = image(101);
    const auto good = envelope(good_image, 14);
    for (int variant = 0; variant != 5; ++variant) {
        Profile profile;
        auto bad = envelope(image(202), 15);
        s::Error expected = s::Error::envelope_digest;
        if (variant == 0) { bad.pop_back(); expected = s::Error::envelope_size; }
        if (variant == 1) { bad.push_back(std::byte{}); expected = s::Error::envelope_size; }
        if (variant == 2) { bad[9] = std::byte{2}; expected = s::Error::envelope_version; }
        if (variant == 3) { bad[0x20] ^= std::byte{1}; expected = s::Error::envelope_baseline; }
        if (variant == 4) bad.back() ^= std::byte{1};
        write_file(profile.root / "save.a", good);
        write_file(profile.root / "save.b", bad);
        auto opened = s::Store::open(profile.root);
        check(opened && opened.load.state == s::LoadState::recovery_required && !opened.load.writable() &&
              opened.load.snapshot.generation() == 14 && same_image(opened.load.snapshot.image(), good_image) &&
              opened.load.slots[1].state == s::SlotState::rejected &&
              opened.load.slots[1].error.phase == s::StorePhase::load_b &&
              opened.load.slots[1].error.codec_error == expected,
              "corrupt/trailing/future/wrong-baseline B exposes good A only as read-only recovery with exact codec error");
        const auto denied = opened.store.commit(view(good_image), 14);
        check(denied.outcome == s::CommitOutcome::not_published && denied.error.code == s::StoreErrc::recovery_required &&
              read_file(profile.root / "save.a") == good && read_file(profile.root / "save.b") == bad,
              "autosave cannot overwrite rejected candidate or good recovery bytes");
        opened.store = {};
        fs::remove(profile.root / "save.a");
        auto only_bad = s::Store::open(profile.root);
        check(only_bad && only_bad.load.state == s::LoadState::recovery_required && !only_bad.load.snapshot,
              "a rejected sole candidate never masquerades as Missing or a new game");
    }
}

void conflicts_duplicates_order_and_exhaustion() {
    Profile profile;
    const auto first = image(1), second = image(2);
    const auto a = envelope(first, 19), b = envelope(second, 19);
    write_file(profile.root / "save.a", a); write_file(profile.root / "save.b", b);
    auto conflicting = s::Store::open(profile.root);
    check(conflicting && conflicting.load.state == s::LoadState::conflict && !conflicting.load.snapshot &&
          conflicting.load.error.code == s::StoreErrc::generation_conflict,
          "equal generations with different bytes conflict, without arbitrary recovery winner");
    check(conflicting.store.commit(view(first), 19).outcome == s::CommitOutcome::not_published &&
          read_file(profile.root / "save.a") == a && read_file(profile.root / "save.b") == b,
          "conflict blocks all publication and preserves both candidates");
    conflicting.store = {};
    write_file(profile.root / "save.b", a);
    auto duplicate = s::Store::open(profile.root);
    check(duplicate && duplicate.load.state == s::LoadState::ready && duplicate.load.snapshot.generation() == 19,
          "identical duplicate generations are harmless and writable");
    const auto next = duplicate.store.commit(view(second), 19);
    check(next.outcome == s::CommitOutcome::published && next.generation == 20 &&
          read_file(profile.root / "save.a") == a, "duplicate selection retains an independently named current good slot");
    duplicate.store = {};
    write_file(profile.root / "save.a", envelope(first, 30));
    write_file(profile.root / "save.b", envelope(second, 4));
    fs::last_write_time(profile.root / "save.a", fs::file_time_type::clock::now() - std::chrono::hours(24));
    auto ordered = s::Store::open(profile.root);
    check(ordered && ordered.load.snapshot.generation() == 30 && same_image(ordered.load.snapshot.image(), first),
          "generation, never a newer modification time, determines the winner");
    ordered.store = {};
    const auto maximum = envelope(first, std::numeric_limits<std::uint64_t>::max());
    write_file(profile.root / "save.a", maximum);
    fs::remove(profile.root / "save.b");
    auto exhausted = s::Store::open(profile.root);
    const auto rejected = exhausted.store.commit(view(second), std::numeric_limits<std::uint64_t>::max());
    check(exhausted && exhausted.load.state == s::LoadState::ready &&
          rejected.outcome == s::CommitOutcome::not_published && rejected.error.code == s::StoreErrc::generation_exhausted &&
          read_file(profile.root / "save.a") == maximum && !fs::exists(profile.root / "save.b"),
          "generation exhaustion is explicit and cannot wrap to zero or damage the current slot");
}

void orphans_are_evidence_not_saves() {
    const auto payload = image(44);
    const auto temp = envelope(payload, 500);
    for (const bool has_good : {false, true}) {
        Profile profile;
        write_file(profile.root / "save.tmp.authored-orphan", temp);
        if (has_good) write_file(profile.root / "save.a", envelope(payload, 2));
        auto opened = s::Store::open(profile.root);
        check(opened && opened.load.state == s::LoadState::recovery_required && opened.load.orphan_temporary &&
              opened.load.error.code == s::StoreErrc::orphan_temporary &&
              bool(opened.load.snapshot) == has_good && opened.load.snapshot.generation() == (has_good ? 2 : 0),
              "even a valid higher-generation orphan is never promoted or treated as Missing");
        const auto refused = opened.store.commit(view(payload), has_good ? 2 : 0);
        check(refused.outcome == s::CommitOutcome::not_published &&
              read_file(profile.root / "save.tmp.authored-orphan") == temp && !fs::exists(profile.root / "save.b"),
              "orphan evidence survives open and refused autosave without implicit repair");
    }
}

void unreadable_and_nonregular_candidates() {
    Profile profile;
    const auto payload = image(3), good = envelope(payload, 1);
    write_file(profile.root / "save.a", good);
    fs::create_directory(profile.root / "save.b");
    auto directory_slot = s::Store::open(profile.root);
    check(directory_slot && directory_slot.load.state == s::LoadState::recovery_required &&
          directory_slot.load.snapshot.generation() == 1 && directory_slot.load.slots[1].state == s::SlotState::rejected,
          "directory occupying a published slot is rejected, not absent or overwritten");
    directory_slot.store = {};
    fs::remove(profile.root / "save.b");
#if defined(_WIN32)
    write_file(profile.root / "save.b", envelope(payload, 2));
    const auto held = CreateFileW((profile.root / "save.b").c_str(), GENERIC_READ | GENERIC_WRITE,
                                  0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(held != INVALID_HANDLE_VALUE, "create real Windows sharing-denial fixture");
    if (held != INVALID_HANDLE_VALUE) {
        auto denied = s::Store::open(profile.root);
        check(denied && denied.load.state == s::LoadState::recovery_required && denied.load.snapshot.generation() == 1 &&
              denied.load.slots[1].error.code == s::StoreErrc::io &&
              denied.load.slots[1].error.native_error == ERROR_SHARING_VIOLATION,
              "unreadable Windows slot preserves native sharing error and read-only good recovery");
        CloseHandle(held);
    }
#else
    fs::create_symlink(profile.root / "missing-target", profile.root / "save.b");
    auto link = s::Store::open(profile.root);
    check(link && link.load.state == s::LoadState::recovery_required && link.load.snapshot.generation() == 1 &&
          link.load.slots[1].error.native_error == ELOOP,
          "dangling slot symlink is present unreadable evidence, never genuinely absent");
    link.store = {};
    fs::remove(profile.root / "save.b");
    check(mkfifo((profile.root / "save.b").c_str(), 0600) == 0, "create real nonregular FIFO fixture");
    auto fifo = s::Store::open(profile.root);
    check(fifo && fifo.load.state == s::LoadState::recovery_required &&
          fifo.load.slots[1].error.code == s::StoreErrc::not_regular_file,
          "FIFO slot is rejected without blocking the loading thread");
    fifo.store = {};
    fs::remove(profile.root / "save.b");
    if (geteuid() != 0) {
        write_file(profile.root / "save.b", envelope(payload, 2));
        check(chmod((profile.root / "save.b").c_str(), 0) == 0, "deny real slot read access");
        auto denied = s::Store::open(profile.root);
        check(denied && denied.load.state == s::LoadState::recovery_required &&
              denied.load.slots[1].error.native_error == EACCES && denied.load.snapshot.generation() == 1,
              "permission-denied slot preserves EACCES and blocks writable recovery");
        check(chmod((profile.root / "save.b").c_str(), 0600) == 0, "restore owned fixture permissions for removal");
    }
#endif
}

void ambiguous_install_freezes_and_preserves() {
    Profile profile;
    const auto old_image = image(7), new_image = image(8);
    const auto old_file = envelope(old_image, 1);
    write_file(profile.root / "save.a", old_file);
    auto opened = s::Store::open(profile.root);
    check(opened && opened.load.state == s::LoadState::ready, "install-error fixture starts writable");
    // A real noncooperating filesystem change makes inactive-slot installation
    // fail. No test hook, mocked write, or synthetic acknowledgment is involved.
    fs::create_directory(profile.root / "save.b");
    const auto result = opened.store.commit(view(new_image), 1);
    check(result.outcome == s::CommitOutcome::indeterminate && result.generation == 0 &&
          result.durability == s::Durability::none && result.error.phase == s::StorePhase::install &&
          result.error.native_error != 0 && read_file(profile.root / "save.a") == old_file,
          "install-attempt error is Indeterminate, never acknowledged or misreported unchanged");
    const auto frozen = opened.store.commit(view(new_image), 1);
    check(frozen.outcome == s::CommitOutcome::not_published && frozen.error.code == s::StoreErrc::session_frozen,
          "ambiguous session refuses every further commit");
    std::vector<fs::path> artifacts;
    for (const auto& entry : fs::directory_iterator(profile.root))
        if (entry.path().filename().string().starts_with("save.tmp.")) artifacts.push_back(entry.path());
    check(artifacts.size() == 1, "ambiguous install preserves its one complete temporary as evidence");
    if (!artifacts.empty()) {
        const auto bytes = read_file(artifacts.front());
        const auto candidate = s::inspect_envelope(bytes);
        check(candidate && candidate.generation == 2 && same_image(candidate.image, new_image),
              "preserved temporary is a completely written and verified generation, not a fake success");
    }
    opened.store = {};
    auto reopened = s::Store::open(profile.root);
    check(reopened && reopened.load.state == s::LoadState::recovery_required && reopened.load.orphan_temporary &&
          reopened.load.snapshot.generation() == 1 && read_file(profile.root / "save.a") == old_file,
          "reopen reports evidence and offers only old good generation read-only, without orphan promotion");
}

#if defined(_WIN32)
int lock_child_if_requested() {
    std::wstring directory(32768, L'\0');
    const auto length = GetEnvironmentVariableW(L"ISLE_SAVE_STORE_LOCK_CHILD", directory.data(),
                                               static_cast<DWORD>(directory.size()));
    if (length == 0) return -1;
    if (length >= directory.size()) return EXIT_FAILURE;
    directory.resize(length);
    auto opened = s::Store::open(fs::path(directory));
    const char ready = opened ? 'R' : 'E';
    DWORD written = 0;
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &ready, 1, &written, nullptr) || written != 1 || !opened)
        return EXIT_FAILURE;
    Sleep(INFINITE);
    return EXIT_FAILURE;
}
#endif
void process_lifetime_lock() {
    Profile profile;
#if defined(_WIN32)
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE input = nullptr, output = nullptr;
    if (!CreatePipe(&input, &output, &attributes, 0)) { check(false, "create child lock handshake pipe"); return; }
    SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0);
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    executable.resize(length);
    std::wstring command = L"\"" + executable + L"\"";
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = output; startup.hStdError = output;
    PROCESS_INFORMATION process{};
    SetEnvironmentVariableW(L"ISLE_SAVE_STORE_LOCK_CHILD", profile.root.c_str());
    const bool created = CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != 0;
    SetEnvironmentVariableW(L"ISLE_SAVE_STORE_LOCK_CHILD", nullptr);
    CloseHandle(output);
    if (!created) { CloseHandle(input); check(false, "start real lock-holding child process"); return; }
    char ready = 0; DWORD received = 0;
    const bool signaled = ReadFile(input, &ready, 1, &received, nullptr) && received == 1 && ready == 'R';
    CloseHandle(input);
    check(signaled, "child acquires the real lock before signaling parent");
    if (signaled) {
        auto busy = s::Store::open(profile.root);
        check(!busy && busy.error.code == s::StoreErrc::lock_busy, "independent Windows process cannot hydrate while locked");
    }
    check(TerminateProcess(process.hProcess, 17) != 0, "terminate real lock holder without destructors");
    check(WaitForSingleObject(process.hProcess, 10000) == WAIT_OBJECT_0, "terminated lock holder exits");
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
#else
    int handshake[2];
    if (pipe(handshake) != 0) { check(false, "create child lock handshake pipe"); return; }
    const auto child = fork();
    if (child == 0) {
        ::close(handshake[0]);
        auto opened = s::Store::open(profile.root);
        const char ready = opened ? 'R' : 'E';
        ssize_t sent;
        do { sent = ::write(handshake[1], &ready, 1); } while (sent < 0 && errno == EINTR);
        if (sent != 1) _exit(2);
        ::close(handshake[1]);
        if (!opened) _exit(1);
        for (;;) pause();
    }
    ::close(handshake[1]);
    if (child < 0) { ::close(handshake[0]); check(false, "fork real lock-holding child process"); return; }
    char ready = 0;
    ssize_t received;
    do { received = ::read(handshake[0], &ready, 1); } while (received < 0 && errno == EINTR);
    ::close(handshake[0]);
    const bool signaled = received == 1 && ready == 'R';
    check(signaled, "child acquires the real lock before signaling parent");
    if (signaled) {
        auto busy = s::Store::open(profile.root);
        check(!busy && busy.error.code == s::StoreErrc::lock_busy, "independent Linux process cannot hydrate while locked");
    }
    check(kill(child, SIGKILL) == 0, "kill real lock holder without destructors");
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    check(waited == child && WIFSIGNALED(status), "killed lock holder is reaped");
#endif
    auto released = s::Store::open(profile.root);
#if defined(_WIN32)
    // Microsoft documents that process-death lock release can be deferred by
    // available system resources; it does not promise instantaneous release.
    for (unsigned attempt = 0; !released && released.error.code == s::StoreErrc::lock_busy && attempt != 100; ++attempt) {
        Sleep(10);
        released = s::Store::open(profile.root);
    }
#endif
    check(released && released.load.state == s::LoadState::missing && fs::exists(profile.root / "save.lock"),
          "OS releases process-lifetime lock after termination without deleting the stable lock name");
}

#if defined(__linux__)
template <class Run>
void run_save_test_child(std::string_view name, Run run) {
    const auto child = fork();
    if (child == 0) {
        const auto before = failures;
        try {
            run();
        } catch (const std::exception& error) {
            check(false, std::string(name) + ": " + error.what());
        }
        _exit(failures == before ? EXIT_SUCCESS : EXIT_FAILURE);
    }
    if (child < 0) { check(false, std::string(name) + ": fork failed"); return; }
    int status = 0;
    pid_t waited;
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited != child) {
        check(false, std::string(name) + ": waitpid failed");
    } else if (WIFSIGNALED(status)) {
        const int signal = WTERMSIG(status);
        check(false, std::string(name) + ": child terminated by signal " + std::to_string(signal) +
              (signal == SIGXFSZ ? " (SIGXFSZ)" : ""));
    } else if (!WIFEXITED(status) || WEXITSTATUS(status) != EXIT_SUCCESS) {
        check(false, std::string(name) + ": unexpected child wait status " + std::to_string(status));
    }
}

bool ready_with_image(const s::OpenResult& opened, std::uint64_t generation,
                      const std::vector<std::byte>& bytes) {
    return opened && opened.load.state == s::LoadState::ready && opened.load.writable() &&
           opened.load.snapshot.generation() == generation && same_image(opened.load.snapshot.image(), bytes);
}

void real_short_write_and_retry() {
    const auto old_image = image(71), new_image = image(72, std::byte{0x72});
    const auto old_file = envelope(old_image, 1);
    const auto new_file = envelope(new_image, 2);
    const auto next = view(new_image);
    enum class PendingSignal { none, thread, process };
    for (const auto sender : {PendingSignal::none, PendingSignal::thread, PendingSignal::process}) {
        const bool already_pending = sender != PendingSignal::none;
        Profile profile;
        const auto slot_a = profile.root / "save.a";
        const auto slot_b = profile.root / "save.b";
        const auto lock = profile.root / "save.lock";
        write_file(slot_a, old_file);
        run_save_test_child(sender == PendingSignal::process ? "process-pending SIGXFSZ" :
                            already_pending ? "thread-pending SIGXFSZ" : "default and unblocked SIGXFSZ", [&] {
            auto opened = s::Store::open(profile.root);
            if (!ready_with_image(opened, 1, old_image)) {
                check(false, "short-write fixture starts with a writable exact generation one");
                return;
            }
            const auto lock_before = read_file(lock);
            const struct rlimit rlimit_no_core{};
            struct rlimit original{};
            const bool limits_ready = getrlimit(RLIMIT_FSIZE, &original) == 0 &&
                original.rlim_cur >= s::envelope_file_bytes && setrlimit(RLIMIT_CORE, &rlimit_no_core) == 0;
            check(limits_ready, "prepare restorable file limit and disable child core files");
            if (!limits_ready) return;

            struct sigaction default_action{};
            default_action.sa_handler = SIG_DFL;
            sigset_t file_limit_signal;
            const bool signal_ready = sigemptyset(&default_action.sa_mask) == 0 &&
                sigaction(SIGXFSZ, &default_action, nullptr) == 0 &&
                sigemptyset(&file_limit_signal) == 0 && sigaddset(&file_limit_signal, SIGXFSZ) == 0 &&
                sigprocmask(already_pending ? SIG_BLOCK : SIG_UNBLOCK, &file_limit_signal, nullptr) == 0 &&
                (!already_pending || (sender == PendingSignal::process ? kill(getpid(), SIGXFSZ) : raise(SIGXFSZ)) == 0);
            check(signal_ready, "install default SIGXFSZ disposition and selected block/pending state");
            if (!signal_ready) return;
            const auto signal_is_preserved = [&] {
                sigset_t mask, pending;
                struct sigaction action{};
                return sigprocmask(SIG_BLOCK, nullptr, &mask) == 0 && sigpending(&pending) == 0 &&
                       sigaction(SIGXFSZ, nullptr, &action) == 0 && action.sa_handler == SIG_DFL &&
                       sigismember(&mask, SIGXFSZ) == already_pending &&
                       sigismember(&pending, SIGXFSZ) == already_pending;
            };
            if (!signal_is_preserved()) {
                check(false, "verify selected SIGXFSZ state before inducing a short write");
                return;
            }

            auto limited = original;
            limited.rlim_cur = 1024;
            if (setrlimit(RLIMIT_FSIZE, &limited) != 0) {
                check(false, "limit child files to 1024 bytes");
                return;
            }
            // Without a caller-owned pending signal, the kernel accepts a
            // partial payload and then produces EFBIG plus SIGXFSZ.
            const auto failed = opened.store.commit(next, 1);
            const bool restored_limit = setrlimit(RLIMIT_FSIZE, &original) == 0;
            check(restored_limit, "restore child file size limit for retry");
            check(signal_is_preserved(), "short write preserves caller SIGXFSZ disposition, mask and pending state");
            const bool unchanged_result = failed.outcome == s::CommitOutcome::not_published &&
                failed.generation == 0 && failed.durability == s::Durability::none &&
                failed.error.code == s::StoreErrc::io && failed.error.phase == s::StorePhase::write_temporary &&
                failed.error.native_error == EFBIG && !failed.cleanup_error;
            check(unchanged_result, "real partial write/EFBIG is NotPublished with no cleanup error");

            std::size_t entries = 0;
            for (const auto& entry : fs::directory_iterator(profile.root)) {
                ++entries;
                check(entry.path() == lock || entry.path() == slot_a, "failed save leaves no new profile entry");
            }
            const bool unchanged_disk = entries == 2 && fs::is_regular_file(slot_a) &&
                read_file(slot_a) == old_file && fs::is_regular_file(lock) && read_file(lock) == lock_before;
            check(unchanged_disk, "failed save preserves exact bank and lock bytes");
            if (!restored_limit || !unchanged_result || !unchanged_disk) return;
            // The default case checks crash-free cold recovery before retry.
            // The pending-signal control also protects same-session retry.
            if (!already_pending) {
                opened.store = {};
                opened = s::Store::open(profile.root);
                const bool cold_unchanged = ready_with_image(opened, 1, old_image) &&
                    opened.load.slots[1].state == s::SlotState::missing && !opened.load.orphan_temporary;
                check(cold_unchanged, "before retry a cold open sees only exact writable generation one");
                if (!cold_unchanged) return;
            }

            const auto retried = opened.store.commit(next, 1);
            check(signal_is_preserved(), "successful retry preserves caller SIGXFSZ state");
            check(retried.outcome == s::CommitOutcome::published && retried.generation == 2 &&
                  retried.durability == s::Durability::linux_file_and_directory_synced && !retried.error,
                  "retry publishes and acknowledges generation two");
            opened.store = {};
            const auto recovered = s::Store::open(profile.root);
            check(ready_with_image(recovered, 2, new_image) && fs::is_regular_file(slot_b) &&
                  read_file(slot_b) == new_file && read_file(slot_a) == old_file,
                  "after retry a cold open sees exact generation two and both bank envelopes are intact");
            if (already_pending) {
                const timespec now{};
                check(sigtimedwait(&file_limit_signal, nullptr, &now) == SIGXFSZ,
                      "caller's preexisting SIGXFSZ is still pending");
                check(sigtimedwait(&file_limit_signal, nullptr, &now) == -1 && errno == EAGAIN,
                      "save did not leave an additional SIGXFSZ queued");
            }
        });
    }
}

void check_regular_mode(const fs::path& path, mode_t mode, std::string_view meaning) {
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
        check(false, std::string(meaning) + ": expected a regular file");
    } else if ((info.st_mode & 07777) != mode) {
        ++failures;
        std::cerr << "FAIL: " << meaning << ": expected 0" << std::oct << mode
                  << ", got 0" << (info.st_mode & 07777) << std::dec << '\n';
    }
}

void restrictive_umask_preserves_save_permissions() {
    const auto payload = image(73);
    const auto file = envelope(payload, 1);
    const auto next = view(payload);
    {
        Profile profile;
        write_file(profile.root / "save.a", file);
        run_save_test_child("fresh lock under owner-restrictive umask", [&] {
            umask(0600); // Deny owner bits without masking accidental group/other access.
            {
                const auto first = s::Store::open(profile.root);
                check(ready_with_image(first, 1, payload), "fresh lock allows reading initial exact save");
                check_regular_mode(profile.root / "save.lock", 0600, "fresh lock has private owner read/write mode");
            }
            const auto reopened = s::Store::open(profile.root);
            check(ready_with_image(reopened, 1, payload), "fresh lock allows cold reopening of exact save");
        });
    }
    {
        Profile profile;
        const auto lock = profile.root / "save.lock";
        write_file(lock, {});
        constexpr mode_t existing_mode = 0640;
        const bool prepared = chmod(lock.c_str(), existing_mode) == 0;
        check(prepared, "author an existing lock with distinct accessible permissions");
        if (!prepared) return;
        run_save_test_child("fresh bank and existing lock under owner-restrictive umask", [&] {
            umask(0600); // Deny owner bits without masking accidental group/other access.
            {
                auto opened = s::Store::open(profile.root);
                check(opened && opened.load.state == s::LoadState::missing && opened.load.writable(),
                      "existing lock remains usable under owner-restrictive umask");
                if (opened) {
                    const auto committed = opened.store.commit(next, 0);
                    check(committed.outcome == s::CommitOutcome::published && committed.generation == 1,
                          "first bank publishes under owner-restrictive umask");
                }
                check_regular_mode(profile.root / "save.a", 0600, "published bank has private owner read/write mode");
            }
            const auto reopened = s::Store::open(profile.root);
            check(ready_with_image(reopened, 1, payload),
                  "cold reopen under owner-restrictive umask recovers the exact bank payload");
            check_regular_mode(lock, existing_mode, "opening an existing lock does not change its permissions");
        });
    }
}
#endif

#if defined(__linux__) && defined(ISLE_SAVE_STORE_TEST_LINK_WRAP)
enum class SaveCut : char {
    before_write = 'w', after_write = 'W',
    before_temp_fsync = 'f', after_temp_fsync = 'F',
    before_rename = 'r', after_rename_before_directory_fsync = 'R',
    after_directory_fsync = 'D', after_ack = 'A',
};

// Armed only around the owned child's Store::commit. Link wrapping is local
// to this executable: no change to the real calls, their results, or Store.
struct SaveObservation {
    SaveCut cut;
    int signal;
    struct stat directory{};
    struct stat temporary{};
    std::size_t written = 0;
    bool found_temporary = false;
    bool renamed_temporary = false;
};
SaveObservation* save_observation = nullptr;

bool same_inode(const struct stat& a, const struct stat& b) noexcept {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool observe_descriptor(int fd, struct stat& info) noexcept {
    const int saved_errno = errno;
    const int result = fstat(fd, &info);
    errno = saved_errno;
    return result == 0;
}

bool describes(int fd, const struct stat& expected) noexcept {
    struct stat info{};
    return observe_descriptor(fd, info) && same_inode(info, expected);
}

bool names_temporary(int fd, const char* name, const struct stat& expected) noexcept {
    struct stat info{};
    const int saved_errno = errno;
    const int result = fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW);
    errno = saved_errno;
    return result == 0 && same_inode(info, expected);
}

[[noreturn]] void signal_and_hold(int signal, char marker) noexcept {
    ssize_t sent;
    do { sent = __real_write(signal, &marker, 1); } while (sent < 0 && errno == EINTR);
    if (sent != 1) _exit(21);
    // No resume path: even if the parent is descheduled, Store cannot run
    // past the boundary or report a result before process termination.
    for (;;) pause();
}

void stop_save_at(SaveCut cut) noexcept {
    if (save_observation->cut == cut)
        signal_and_hold(save_observation->signal, static_cast<char>(cut));
}

[[noreturn]] void write_interrupted_save(const fs::path& directory, s::ImageView next,
                                         SaveCut cut, int signal) noexcept {
    try {
        auto writer = s::Store::open(directory);
        SaveObservation observation{cut, signal};
        if (!writer || !writer.load.writable() || writer.load.snapshot.generation() != 2 ||
            stat(directory.c_str(), &observation.directory) != 0)
            _exit(22);
        save_observation = &observation;
        const auto result = writer.store.commit(next, 2);
        save_observation = nullptr;
        const bool acknowledged = result.outcome == s::CommitOutcome::published && result.generation == 3 &&
            result.durability == s::Durability::linux_file_and_directory_synced && !result.error &&
            !result.cleanup_error;
        signal_and_hold(signal, acknowledged ? static_cast<char>(SaveCut::after_ack) : 'E');
    } catch (...) {
        _exit(23); // Never unwind the parent's owned fixture in the forked process.
    }
}

class SaveWriterChild {
public:
    SaveWriterChild(pid_t child, int signal) noexcept : child_(child), signal_(signal) {}
    SaveWriterChild(const SaveWriterChild&) = delete;
    SaveWriterChild& operator=(const SaveWriterChild&) = delete;
    ~SaveWriterChild() {
        if (child_ > 0) (void)kill_and_reap();
        ::close(signal_);
    }

    char wait_for_boundary() const noexcept {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;) {
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0) return '\0';
            pollfd ready{signal_, POLLIN, 0};
            const int result = poll(&ready, 1, static_cast<int>(remaining));
            if (result < 0 && errno == EINTR) continue;
            if (result <= 0 || !(ready.revents & POLLIN)) return '\0';
            char marker = '\0';
            const auto read_count = ::read(signal_, &marker, 1);
            if (read_count < 0 && errno == EINTR) continue;
            return read_count == 1 ? marker : '\0';
        }
    }

    bool kill_and_reap() noexcept {
        const auto child = std::exchange(child_, -1);
        const bool killed = kill(child, SIGKILL) == 0;
        int status = 0;
        // Reap only after forced termination, including on timeout or an
        // exception. Never wait for the intentionally parked writer to exit.
        pid_t waited;
        do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
        return killed && waited == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
    }

private:
    pid_t child_;
    int signal_;
};

void interrupted_writer_recovers_whole_generations() {
    struct Case {
        SaveCut cut;
        std::string_view name;
        bool installed;
    };
    constexpr Case cases[] = {
        {SaveCut::before_write, "before-first-save-write", false},
        {SaveCut::after_write, "after-complete-save-write", false},
        {SaveCut::before_temp_fsync, "before-temporary-fsync", false},
        {SaveCut::after_temp_fsync, "after-temporary-fsync", false},
        {SaveCut::before_rename, "before-inactive-slot-replacement", false},
        {SaveCut::after_rename_before_directory_fsync, "after-replacement-before-directory-fsync", true},
        {SaveCut::after_directory_fsync, "after-directory-fsync-before-ack", true},
        {SaveCut::after_ack, "after-linux-save-ack", true},
    };
    Profile profile;
    const auto inactive = image(90, std::byte{0x19});
    const auto current = image(91, std::byte{0x36});
    const auto next = image(92, std::byte{0x73});
    const auto inactive_file = envelope(inactive, 1);
    const auto current_file = envelope(current, 2);
    const auto next_file = envelope(next, 3);
    const auto next_view = view(next);
    for (const auto& test : cases) {
        const auto expect = [&](bool okay, std::string_view meaning) {
            if (!okay) check(false, std::string(test.name) + ": " + std::string(meaning));
        };
        const auto directory = profile.root / test.name;
        fs::create_directory(directory);
        {
            auto seed = s::Store::open(directory);
            const bool seeded = seed && seed.store.commit(view(inactive), 0).outcome == s::CommitOutcome::published &&
                seed.store.commit(view(current), 1).outcome == s::CommitOutcome::published;
            expect(seeded, "seed a committed current and a distinct inactive generation");
            if (!seeded) continue;
        } // Do not inherit a live Store or its lock across fork.

        const auto lock = directory / "save.lock";
        struct stat lock_before{};
        const bool locked_fixture = stat(lock.c_str(), &lock_before) == 0;
        expect(locked_fixture, "seed has a stable lock inode");
        if (!locked_fixture) continue;

        int signal[2];
        if (pipe(signal) != 0) { expect(false, "create boundary handshake pipe"); continue; }
        const auto pid = fork();
        if (pid == 0) {
            ::close(signal[0]);
            write_interrupted_save(directory, next_view, test.cut, signal[1]);
        }
        ::close(signal[1]);
        if (pid < 0) { ::close(signal[0]); expect(false, "fork independent save writer"); continue; }
        SaveWriterChild child(pid, signal[0]);

        const char marker = child.wait_for_boundary();
        const bool reached = marker == static_cast<char>(test.cut);
        expect(reached, marker == static_cast<char>(SaveCut::after_ack)
            ? "Store acknowledged without reaching the selected boundary"
            : marker == 'E' ? "Store returned without a valid Linux acknowledgment"
                            : "writer did not signal the selected boundary within the deadline");
        if (reached) {
            auto busy = s::Store::open(directory);
            expect(!busy && busy.error.code == s::StoreErrc::lock_busy &&
                   busy.error.phase == s::StorePhase::acquire_lock,
                   "an independent Store cannot hydrate while the interrupted writer owns the lock");
        }
        const bool killed = child.kill_and_reap();
        expect(killed, "writer was killed at its checkpoint and reaped without Store destructors");
        if (!reached || !killed) continue;

        struct stat lock_after{};
        expect(stat(lock.c_str(), &lock_after) == 0 && same_inode(lock_before, lock_after),
               "writer death did not replace or remove the stable lock file");
        auto reopened = s::Store::open(directory);
        const auto generation = test.installed ? 3u : 2u;
        expect(reopened && reopened.load.snapshot.generation() == generation &&
               same_image(reopened.load.snapshot.image(), test.installed ? next : current),
               "fresh Store acquires the released lock and sees the exact selected whole image");
        if (test.installed) {
            expect(reopened && reopened.load.state == s::LoadState::ready && reopened.load.writable() &&
                   !reopened.load.orphan_temporary && !reopened.load.error,
                   "successful rename is visible to a fresh process session without recovery");
        } else {
            expect(reopened && reopened.load.state == s::LoadState::recovery_required && !reopened.load.writable() &&
                   reopened.load.orphan_temporary && reopened.load.error.code == s::StoreErrc::orphan_temporary,
                   "even a complete temporary is only recovery evidence, not a new save or implicit initialization");
            if (reopened) {
                const auto refused = reopened.store.commit(next_view, 2);
                expect(refused.outcome == s::CommitOutcome::not_published && refused.generation == 0 &&
                       refused.durability == s::Durability::none && refused.error.code == s::StoreErrc::recovery_required,
                       "recovery cannot acknowledge or implicitly repair the interrupted save");
            }
        }
        const auto slot_a = directory / "save.a";
        const auto slot_b = directory / "save.b";
        expect(fs::is_regular_file(slot_a) && read_file(slot_a) == (test.installed ? next_file : inactive_file),
               "inactive slot is exactly its old envelope before rename and exactly the new envelope after rename");
        expect(fs::is_regular_file(slot_b) && read_file(slot_b) == current_file,
               "previous current slot remains byte-exact at every interruption");

        std::size_t temporaries = 0;
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (!entry.path().filename().string().starts_with("save.tmp.")) continue;
            ++temporaries;
            expect(entry.is_regular_file() && (test.cut == SaveCut::before_write
                       ? entry.file_size() == 0 : read_file(entry.path()) == next_file),
                   "orphan bytes are unchanged by reopening and refused recovery writes");
        }
        expect(temporaries == (test.installed ? 0u : 1u),
               "one orphan remains before rename; no temporary remains after rename");
    }
}
#endif
} // namespace

#if defined(__linux__) && defined(ISLE_SAVE_STORE_TEST_LINK_WRAP)
extern "C" ssize_t __wrap_write(int fd, const void* bytes, std::size_t size) {
    auto* observation = save_observation;
    if (!observation) return __real_write(fd, bytes, size);
    struct stat info{};
    if (!observe_descriptor(fd, info) || !S_ISREG(info.st_mode))
        return __real_write(fd, bytes, size);
    if (!observation->found_temporary) {
        observation->temporary = info;
        observation->found_temporary = true;
    }
    if (!same_inode(info, observation->temporary)) return __real_write(fd, bytes, size);
    if (observation->written == 0) stop_save_at(SaveCut::before_write);
    const auto result = __real_write(fd, bytes, size);
    if (result > 0) {
        observation->written += static_cast<std::size_t>(result);
        if (observation->written == s::envelope_file_bytes) stop_save_at(SaveCut::after_write);
    }
    return result;
}

extern "C" int __wrap_fsync(int fd) {
    const auto* observation = save_observation;
    if (!observation) return __real_fsync(fd);
    if (observation->found_temporary && describes(fd, observation->temporary)) {
        stop_save_at(SaveCut::before_temp_fsync);
        const auto result = __real_fsync(fd);
        if (result == 0) stop_save_at(SaveCut::after_temp_fsync);
        return result;
    }
    const bool directory_after_rename = observation->renamed_temporary && describes(fd, observation->directory);
    // No filesystem mutation separates the successful rename from entry to
    // directory fsync. This cut proves both sides of that interval, not power loss.
    if (directory_after_rename) stop_save_at(SaveCut::after_rename_before_directory_fsync);
    const auto result = __real_fsync(fd);
    if (directory_after_rename && result == 0) stop_save_at(SaveCut::after_directory_fsync);
    return result;
}

extern "C" int __wrap_renameat(int from_fd, const char* from, int to_fd, const char* to) {
    auto* observation = save_observation;
    const bool install = observation && observation->found_temporary &&
        describes(from_fd, observation->directory) && describes(to_fd, observation->directory) &&
        names_temporary(from_fd, from, observation->temporary);
    if (install) stop_save_at(SaveCut::before_rename);
    const auto result = __real_renameat(from_fd, from, to_fd, to);
    if (install && result == 0) observation->renamed_temporary = true;
    return result;
}
#endif

int main(int argc, char** argv) {
#if defined(_WIN32)
    if (const int child = lock_child_if_requested(); child != -1) return child;
#endif
    static_assert(!std::is_copy_constructible_v<s::Store>);
    static_assert(std::is_nothrow_move_constructible_v<s::Store>);
    static_assert(std::is_same_v<decltype(s::Snapshot{}.image().bytes()), std::span<const std::byte>>);
    try {
#if defined(__linux__)
        if (argc == 2) {
            const std::string_view name = argv[1];
            if (name == "real_short_write_and_retry") real_short_write_and_retry();
            else if (name == "restrictive_umask_preserves_save_permissions") restrictive_umask_preserves_save_permissions();
            else check(false, "unknown save-store regression case");
            return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
#else
        (void)argv;
#endif
        if (argc != 1) {
            check(false, "expected at most one save-store regression case");
            return EXIT_FAILURE;
        }
        arguments_and_missing();
        generations_snapshots_and_moves();
        rejected_candidates_preserve_recovery();
        conflicts_duplicates_order_and_exhaustion();
        orphans_are_evidence_not_saves();
        unreadable_and_nonregular_candidates();
        ambiguous_install_freezes_and_preserves();
        process_lifetime_lock();
#if defined(__linux__)
        real_short_write_and_retry();
        restrictive_umask_preserves_save_permissions();
#if defined(ISLE_SAVE_STORE_TEST_LINK_WRAP)
        interrupted_writer_recovers_whole_generations();
#endif
#endif
    } catch (const std::exception& error) {
        ++failures; std::cerr << "FAIL: filesystem regression exception: " << error.what() << '\n';
    }
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

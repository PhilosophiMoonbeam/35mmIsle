#include "game_audio.hpp"
#include "item_flute.hpp"
#include "audio_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace g = isle::game_audio;
namespace a = isle::audio;
namespace f = isle::audio_test;
namespace items = isle::items;
namespace {
int failures = 0;
void check(bool value, std::string_view text) {
    if (!value) { ++failures; std::cerr << "FAIL: " << text << '\n'; }
}
g::Resources resources(std::uint32_t release_us = 6000, std::uint32_t decay_us = 0xffffffff) {
    f::Fixture fixture;
    f::put32(*fixture.bank, 84, decay_us);
    f::put32(*fixture.bank, 88, release_us);
    auto bank = fixture.decode();
    auto bytes = std::make_shared<a::Bytes>(92);
    (*bytes)[0] = std::byte{'S'}; (*bytes)[1] = std::byte{'1'};
    f::put16(*bytes, 2, 1); f::put32(*bytes, 4, 12); f::put32(*bytes, 8, 80);
    f::put32(*bytes, 12, 68); f::put32(*bytes, 12 + 64, 48);
    const std::array<unsigned, 12> track{0, 0xc0, 0, 0, 0x90, 60, 127, 48, 48, 0xff, 0x2f, 0};
    for (unsigned i = 0; i < track.size(); ++i) (*bytes)[80 + i] = std::byte(track[i]);
    auto sequence = a::hydrate_sequences(bytes);
    check(bool(bank) && bool(sequence), "authored bank and compact sequence hydrate");
    g::Resources r;
    r.sounds = bank.asset; r.music = bank.asset; r.sequences = sequence.asset;
    r.coefficients = f::coefficients(); r.priorities = {100};
    return r;
}
// Authored finite sequences exercise native note/termination and independent
// players. This CPU fixture acknowledges ownership only; actual song identity
// and PCM influence are qualified by the private RSP Flute consumer.
constexpr std::array<std::uint32_t, 4> flute_tempos{240000, 320000, 400000, 480000};
g::Resources flute_resources(bool short_song = false, std::uint32_t second_division = 48) {
    auto result = resources(0);
    constexpr std::uint32_t table_bytes = 36, payload_bytes = 85, stride = 86;
    auto bytes = std::make_shared<a::Bytes>(table_bytes + flute_tempos.size() * stride);
    (*bytes)[0] = std::byte{'S'}; (*bytes)[1] = std::byte{'1'};
    f::put16(*bytes, 2, static_cast<std::uint16_t>(flute_tempos.size()));
    for (std::uint32_t song = 0; song < flute_tempos.size(); ++song) {
        const auto offset = table_bytes + song * stride;
        f::put32(*bytes, 4 + song * 8, offset);
        f::put32(*bytes, 8 + song * 8, payload_bytes);
        f::put32(*bytes, offset, 68); f::put32(*bytes, offset + 64, song == 1 ? second_division : 48);
        const auto tempo = flute_tempos[song];
        const unsigned duration = short_song ? 16 : 127;
        const std::array<unsigned, 17> track{
            0, 0xff, 0x51, tempo >> 16, (tempo >> 8) & 255u, tempo & 255u,
            0, 0xc0, 0, 0, 0x90, 60 + song, 127, duration, duration, 0xff, 0x2f};
        for (std::size_t i = 0; i < track.size(); ++i)
            (*bytes)[offset + 68 + i] = std::byte(track[i]);
    }
    auto sequences = a::hydrate_sequences(bytes);
    check(bool(sequences), "four distinct authored flute scheduling sequences hydrate");
    result.sequences = sequences.asset;
    return result;
}
struct Consumer {
    g::Output::State state = g::Output::State::ready;
    std::uint32_t rate = g::source_rate, limit = 0;
    bool fail_submit = false, fail_finish = false;
    std::uint64_t accepted = 0;
    std::array<std::int16_t, 65536> storage{};
    unsigned finishes = 0, submissions = 0;
    std::uint32_t offered_frames = 0;
    // CPU-contract-only executor fixture: no RSP readiness or PCM claim.
    const std::uint32_t* borrowed = nullptr;
    bool fail_initialize = false;
    unsigned resets = 0, retirements = 0;
    g::Session* observed_session = nullptr;
    std::uint64_t reset_epoch = 0, accepted_at_reset = 0;
    bool reset_quiescent = false;
    static bool initialize(void* p, std::span<std::uint32_t> words) noexcept {
        auto& c = *static_cast<Consumer*>(p); c.borrowed = words.data();
        return !c.fail_initialize && words.size_bytes() == a::AudioService::rdram_bytes;
    }
    static bool ready(void* p, std::span<std::uint32_t> words) noexcept {
        const auto& c = *static_cast<Consumer*>(p); return c.borrowed == words.data() && !c.fail_initialize;
    }
    static void reset(void* p) noexcept {
        auto& c = *static_cast<Consumer*>(p);
        ++c.resets;
        if (auto* session = c.observed_session) {
            auto& service = session->service();
            c.reset_epoch = session->source_frame_epoch();
            c.accepted_at_reset = c.accepted;
            c.reset_quiescent = !service.has_lease() && service.voices_retired() &&
                service.rdram_words().data() == c.borrowed && session->accepted_frames() == c.accepted;
        }
    }
    static void retire(void* p) noexcept {
        auto& c = *static_cast<Consumer*>(p); c.borrowed = nullptr; ++c.retirements;
    }
    g::Executor executor() noexcept { return {this, initialize, ready, reset, retire}; }
    static g::Output::Info inspect(void* p) noexcept {
        const auto& c = *static_cast<Consumer*>(p); return {c.state, c.rate};
    }
    static g::Output::Acceptance submit(void* p, std::span<const std::int16_t> samples) noexcept {
        auto& c = *static_cast<Consumer*>(p);
        ++c.submissions;
        c.offered_frames = static_cast<std::uint32_t>(samples.size() / 2);
        if (c.state != g::Output::State::ready) return {};
        const auto n = std::min(c.limit, c.offered_frames);
        if ((c.accepted + n) * 2 > c.storage.size()) return {};
        std::copy_n(samples.begin(), n * 2u, c.storage.begin() + static_cast<std::ptrdiff_t>(c.accepted * 2));
        c.accepted += n;
        if (c.fail_submit) return {g::Output::Submit::failed, n};
        return {n == c.offered_frames ? g::Output::Submit::accepted : g::Output::Submit::would_block, n};
    }
    static bool finish(void* p) noexcept {
        auto& c = *static_cast<Consumer*>(p); ++c.finishes;
        if (c.fail_finish) return false;
        c.state = g::Output::State::draining; return true;
    }
    static g::Output::State poll(void* p) noexcept { return static_cast<Consumer*>(p)->state; }
    g::Output output() noexcept { return {this, inspect, submit, finish, poll}; }
};
g::CreateResult make(Consumer& consumer, std::uint32_t release_us = 6000, std::uint32_t decay_us = 0xffffffff) {
    const std::array sections{a::effects::Section{0, 160, 1000, -1000, 2000}};
    return g::Session::create(resources(release_us, decay_us), {a::effects::Routing::network, 512, sections}, consumer.output(), consumer.executor());
}
g::CreateResult make_flute(Consumer& consumer, bool short_song = false) {
    const std::array sections{a::effects::Section{0, 160, 1000, -1000, 2000}};
    return g::Session::create(flute_resources(short_song), {a::effects::Routing::network, 512, sections},
                              consumer.output(), consumer.executor());
}
// CPU-only ownership acknowledgements: no RSP/PCM-generation claim. Authored
// sentinels explicitly write the producer's leased PCM range to verify slicing.
void cpu_complete(g::Session& s, const a::TaskView& task, bool sentinels = false) {
    if (sentinels) {
        auto* bytes = reinterpret_cast<unsigned char*>(s.service().rdram_words().data());
        for (std::uint32_t i = 0; i < task.frame_count * 2; ++i) {
            const auto frame = static_cast<int>(i / 2u + 1u);
            const auto sign = frame % 2 != 0 ? -1 : 1;
            // An odd gap gives a truncated average distinct from both channels.
            const auto value = static_cast<std::uint16_t>(sign * (frame + 3 * static_cast<int>(i % 2u)));
            bytes[(task.pcm_address + i * 2) ^ 3u] = static_cast<unsigned char>(value >> 8);
            bytes[(task.pcm_address + i * 2 + 1) ^ 3u] = static_cast<unsigned char>(value);
        }
    }
    check(s.complete(task.token, true) == a::Error::none, "CPU protocol acknowledges matching task only");
}
bool cpu_tick(g::Session& session, std::uint64_t ordinal, std::uint64_t ns, std::uint32_t expected_command = 0) {
    const auto before = session.source_frame_epoch();
    auto error = session.retrace(ordinal, ns);
    check(error == a::Error::none, "CPU consumer independent scheduler notification succeeds");
    if (error != a::Error::none) return false;
    error = session.submit();
    check(error == a::Error::none, "CPU consumer accepts the preceding source-gated PCM owner");
    if (error != a::Error::none) return false;
    check(session.source_frame_epoch() == before, "scheduler/output progression alone retains the source equality epoch");
    a::TaskView task;
    error = session.build(task);
    check(error == a::Error::none, "CPU consumer progresses real native command/voice state without terminal generation failure");
    if (error != a::Error::none) {
        if (task.token.serial != 0) session.complete(task.token, false);
        return false;
    }
    check((task.token.serial != 0) == (session.source_frame_epoch() != before),
          "CPU service iteration changes source epoch exactly for an actual admitted build");
    if (expected_command) {
        const auto words = session.service().rdram_words().subspan(task.command_address / 4, task.command_bytes / 4);
        bool found = false;
        for (std::size_t word = 0; word + 1 < words.size(); word += 2)
            found |= words[word] == expected_command;
        check(found, "producer emits the requested voice command in the expected task");
    }
    if (task.token.serial != 0) {
        cpu_complete(session, task);
        if (session.state() == g::Session::State::failed) return false;
        error = session.submit();
        check(error == a::Error::none, "CPU consumer retains the next source-gated PCM owner");
        if (error != a::Error::none) return false;
        check(session.source_frame_epoch() == task.service_id, "completion and PCM acceptance retain the actual built service identity");
    }
    return true;
}
void tempo_follows_the_requested_song() {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "tempo fixture creates"); return; }
    auto& session = *made.session;
    constexpr std::uint32_t tempo = 240000;
    check(session.play_song(0, 0) == a::Error::none && session.bgm_tempo(0, tempo) == a::Error::none,
          "the GAME facade accepts tempo for a requested but not yet bound song");
    check(session.bgm_tempo(0, 47) == a::Error::invalid_parameter,
          "division 48 rejects a sub-microsecond tick without replacing the pending tempo");
    std::uint64_t tick = 0;
    auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 1000000000ull / 60); };
    for (unsigned i = 0; i < 8; ++i)
        if (!step()) return;
    std::uint32_t actual = 0;
    check(session.bgm_playing(0) && session.get_bgm_tempo(0, actual) == a::Error::none && actual == tempo,
          "new music remains playable and commits the requested tempo");
    check(session.bgm_tempo(0, 47) == a::Error::invalid_parameter,
          "the same unrepresentable tempo cannot poison already-playing music");
    check(session.play_song(1, 0) == a::Error::none && session.bgm_tempo(1, tempo * 2) == a::Error::none &&
          session.stop_song(1) == a::Error::none, "stop cancels the second pending cue and its tempo together");
    for (unsigned i = 0; i < 8; ++i)
        if (!step()) return;
    check(!session.bgm_playing(1) && session.get_bgm_tempo(1, actual) == a::Error::none && actual == 0 &&
          session.get_bgm_tempo(0, actual) == a::Error::none && actual == tempo,
          "cancelled pending tempo cannot start or change either music player");
}
void tempo_checks_a_published_binding_after_cancellation() {
    Consumer sink; sink.limit = 1024;
    const std::array sections{a::effects::Section{0, 160, 1000, -1000, 2000}};
    auto made = g::Session::create(flute_resources(true, 96), {a::effects::Routing::network, 512, sections},
                                  sink.output(), sink.executor());
    if (!made) { check(false, "replacement tempo fixture creates"); return; }
    auto& session = *made.session;
    check(session.play_song(0, 0) == a::Error::none, "request the short division-48 cue");
    std::uint64_t tick = 0;
    auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 1000000000ull / 60); };
    for (unsigned i = 0; i < 20; ++i)
        if (!step()) return;
    std::uint32_t tempo = 0;
    check(!session.bgm_playing(0) && session.get_bgm_tempo(0, tempo) == a::Error::none && tempo == flute_tempos[0],
          "the stopped division-48 player retains its committed binding");
    check(session.play_song(0, 1) == a::Error::none, "request its division-96 replacement");
    if (!step() || !step()) return;
    check(session.get_bgm_tempo(0, tempo) == a::Error::none && tempo == flute_tempos[0],
          "the replacement publishes before its bind is committed");
    check(session.stop_song(0) == a::Error::none && session.bgm_tempo(0, 48) == a::Error::invalid_parameter &&
          session.bgm_tempo(0, 96) == a::Error::none,
          "validation uses the published division, not the stopped cue or a cleared GAME request");
    for (unsigned i = 0; i < 10; ++i)
        if (!step()) return;
    check(session.state() == g::Session::State::ready && !session.bgm_playing(0),
          "valid edit and cancellation retire without failing the audio session");
}
void stop_retargets_the_natural_release() {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink, 500000);
    if (!made) { check(false, "long-release fixture creates"); return; }
    auto& session = *made.session;
    check(session.play_song(0, 0) == a::Error::none, "start the authored finite song");
    std::uint64_t tick = 0;
    auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 1000000000ull / 60); };
    // At the default tempo, the 48-tick track reaches EOT near 500 ms,
    // well before the authored 500 ms release tail finishes.
    for (unsigned i = 0; i < 35; ++i)
        if (!step()) return;
    check(session.bgm_playing(0), "natural end has not discarded the authored release");
    check(session.stop() == a::Error::none, "GAME requests explicit Stop during the natural release");
    for (unsigned i = 0; i < 10 && session.state() != g::Session::State::draining; ++i)
        if (!step()) return;
    check(session.state() == g::Session::State::draining && sink.finishes == 1 && session.service().voices_retired(),
          "one explicit Stop shortens the remaining tail to 50 ms and lets the real GAME consumer drain");
}
void local_bootstrap_and_first_update(bool tick_before_build) {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink); if (!made) { check(false, "bootstrap command owner initializes"); return; }
    auto& session = *made.session;
    const g::Session& source = session;
    check(source.source_frame_epoch() == 0, "source equality epoch begins before the first actual build");
    int sound = -1;
    check(session.play_sound(0, {}, sound) == a::Error::none && sound == 0, "first source sound request queues before publication");
    if (tick_before_build) check(session.retrace(10, 0) == a::Error::none, "already-running scheduler can queue its first notification before initial build");
    a::TaskView initial;
    check(session.build(initial) == a::Error::none && initial.token.serial != 0, "initial source task publishes exactly once");
    const auto epoch = source.source_frame_epoch();
    check(epoch != 0 && initial.service_id == epoch, "bootstrap publishes the existing actual service identity as equality epoch");
    cpu_complete(session, initial);
    check(source.source_frame_epoch() == epoch, "task completion cannot manufacture another source audio frame");
    if (!tick_before_build) check(session.retrace(10, 0) == a::Error::none, "first source tick supplies the deferred post-initial-build update");
    check(session.submit() == a::Error::none && sink.accepted == 0 && session.native_ai_frames() == 0 &&
          session.service().has_lease(), "ordinal10 is only the session's first notification, never bootstrap output credit");
    check(source.source_frame_epoch() == epoch, "first scheduler tick and deferred source command update do not advance the build epoch");
    check(session.retrace(15, 16666667) == a::Error::none && session.submit() == a::Error::none &&
          sink.accepted == initial.frame_count && !session.service().has_lease(),
          "second actual notification releases initial PCM independently of external ordinal gaps");
    a::TaskView next;
    check(session.build(next) == a::Error::none && next.token.serial != 0, "next source task consumes first-tick published commands");
    check(source.source_frame_epoch() != epoch && next.service_id == source.source_frame_epoch(),
          "only the next admitted actual build publishes a distinct equality epoch");
    cpu_complete(session, next);
    check(session.retrace(16, 33333334) == a::Error::none && session.submit() == a::Error::none &&
          !session.service().has_lease() && !session.service().voices_retired(),
          "first tick's SFX update reaches an actual bound native voice in the next task, not a silent extra task");
    check(session.stop() == a::Error::none, "bootstrap regression requests genuine source retirement");
    for (std::uint64_t tick = 1; tick <= 12 && session.state() != g::Session::State::draining; ++tick)
        if (!cpu_tick(session, 16 + tick, (2 + tick) * 16666667)) return;
    check(session.state() == g::Session::State::draining && session.service().voices_retired(),
          "bootstrap command owner retires all real native task/voice/PCM users before drain");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none, "bootstrap regression finishes its checked owned consumer");
}
void reordered_sfx_descriptor_reuse() {
    Consumer sink; sink.limit = 1024;
    // Zero release retires at the actual stop callback. Finite decay also
    // lets untouched voices expire naturally after the descriptor reuse.
    auto made = make(sink, 0, 200000); if (!made) { check(false, "zero-release ownership fixture initializes"); return; }
    auto& session = *made.session;
    for (unsigned i = 0; i < g::sound_slots; ++i) {
        int slot = -1;
        check(session.play_sound(0, {}, slot) == a::Error::none && slot == static_cast<int>(i),
              "ten independent facade slots reserve genuine native sound starts");
    }
    a::TaskView initial;
    check(session.build(initial) == a::Error::none, "SFX generation regression publishes bootstrap");
    cpu_complete(session, initial);
    std::uint64_t tick = 0;
    auto step = [&](std::uint32_t expected_command = 0) {
        ++tick; return cpu_tick(session, tick, tick * 1000000000ull / 60, expected_command);
    };
    if (!step() || !step()) return;
    const auto old_request = session.sound_request_serial(9);
    const auto expiring_request = session.sound_request_serial(1);
    check(old_request != 0 && expiring_request != 0 && session.playing_sound(1) == 0,
          "bound fixture has live old and naturally expiring requests");
    check(session.sound_priority(9, 1) == a::Error::none, "later facade slot becomes the genuine lowest-priority steal candidate");
    int replacement = -1;
    check(session.play_sound(0, {.pitch = 0.5f}, replacement) == a::Error::none && replacement == 9 &&
          session.stop_sound(0) == a::Error::none, "steal slot9 while retiring slot0 in the same source command window");
    const auto new_request = session.sound_request_serial(9);
    check(new_request != 0 && new_request != old_request && session.playing_sound(9) == 0,
          "steal publishes a new request and keeps its marker until the actual retirement");
    if (!step()) return;
    check(session.playing_sound(9) == -1 && session.sound_request_serial(9) == new_request,
          "descriptor retirement clears the GAME marker but not the queued replacement identity");
    // Same-ID replacement is indistinguishable to a stale GAME slot guard
    // unless descriptor retirement clears the marker before delayed binding.
    if (session.playing_sound(9) == 0)
        check(session.stop_sound(9) == a::Error::none, "stale GAME guard stop succeeds when the marker matches");
    if (!step()) return;
    check(session.playing_sound(9) == -1 && session.sound_request_serial(9) == new_request,
          "delayed binding preserves the replacement identity without republishing the GAME marker");
    // Slot9's delayed replacement reuses native descriptor0. Slot0's new start
    // consequently takes native descriptor9: facade/native order now differs.
    int earlier = -1;
    check(session.play_sound(0, {}, earlier) == a::Error::none && earlier == 0, "earlier facade slot reenters after out-of-order descriptor retirement");
    // Only the replacement starts at half speed: RESAMPLE INIT, Q15 ratio 1/2.
    if (!step(0x05014000u)) return;
    check(session.playing_sound(9) == -1 && session.sound_request_serial(9) == new_request,
          "the stale guard left the replacement playing with its own identity");
    if (!step()) return;
    check(session.stop_sound(0) == a::Error::none, "earlier facade playback retires before the later playback");
    if (!step()) return;
    check(session.play_sound(0, {}, earlier) == a::Error::none && earlier == 0 &&
          session.stop_sound(9) == a::Error::none, "earlier pending start and later native-descriptor retirement share one update");
    check(session.sound_request_serial(9) == 0, "explicit stop clears even the markerless replacement identity");
    if (!step()) return;
    check(session.state() == g::Session::State::ready && session.playing_sound(0) == 0 &&
          session.playing_sound(9) == -1,
          "all old generations retire before an earlier allocation can reuse the later facade slot's descriptor");
    if (!step()) return;
    check(session.playing_sound(1) == 0 && session.sound_request_serial(1) == expiring_request,
          "another live request survives the descriptor reorder before its authored expiry");
    for (unsigned i = 0; i < 24 && session.playing_sound(1) >= 0; ++i)
        if (!step()) return;
    check(session.playing_sound(1) == -1 && session.sound_request_serial(1) == 0,
          "natural descriptor expiry clears both the GAME marker and logical request identity");
    check(session.stop() == a::Error::none, "reordered SFX graph requests genuine drain");
    for (unsigned i = 0; i < 12 && session.state() != g::Session::State::draining; ++i)
        if (!step()) return;
    check(session.state() == g::Session::State::draining && session.service().voices_retired(),
          "reordered native descriptors, physical voices and PCM owners retire without capacity inflation or stale generations");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none, "reordered SFX checked consumer completes drain");
}
void absent_sound_and_idle_aging() {
    Consumer sink;
    auto made = make(sink);
    if (!made) { check(false, "absent-sound boundary owner initializes"); return; }
    auto& session = *made.session;
    for (unsigned i = 0; i < g::sound_slots; ++i) {
        int slot = -1;
        check(session.play_sound(0, {}, slot) == a::Error::none && slot == static_cast<int>(i),
              "equal-priority starts reserve each source slot");
    }
    int slot = -1;
    check(session.play_sound(0, {}, slot) == a::Error::none && slot == 0,
          "oldest queued source slot is replaced before aging saturation");
    // Every ordinary absent request still ages slots. Saturation turns the
    // newer slot0 and older slot1 into a tie, resolved in source slot order.
    bool ordinary = true;
    for (unsigned i = 0; i < 255; ++i) {
        slot = 99;
        ordinary &= session.play_sound(std::numeric_limits<std::uint32_t>::max(), {}, slot) ==
                    a::Error::none && slot == -1;
    }
    check(ordinary, "absent sounds return ordinary -1 without reporting a service error");
    check(session.play_sound(0, {}, slot) == a::Error::none && slot == 0,
          "absent requests retain saturating idle aging and its observable steal precedence");
    auto malformed = g::Parameters{};
    malformed.pitch = 0.0f;
    check(session.play_sound(0, malformed, slot) == a::Error::invalid_parameter && slot == -1,
          "ordinary absence does not suppress malformed-parameter failures");
    check(session.stop_sounds() == a::Error::none, "queued boundary requests cancel without a descriptor");
}

enum class PendingControl { none, volume, pan, pitch, reverb };

std::vector<std::vector<std::uint8_t>> pending_sound_commands(PendingControl control) {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "pending-volume producer initializes"); return {}; }
    auto& session = *made.session;
    int slot = -1;
    check(session.play_sound(0, {0x3000, 64, 0, 1.0f}, slot) == a::Error::none && slot >= 0,
          "explicit-volume sound queues before descriptor binding");
    a::Error result = a::Error::none;
    switch (control) {
        case PendingControl::none: break;
        case PendingControl::volume: result = session.sound_volume(static_cast<unsigned>(slot), 0); break;
        case PendingControl::pan: result = session.sound_pan(static_cast<unsigned>(slot), 0); break;
        case PendingControl::pitch: result = session.sound_pitch(static_cast<unsigned>(slot), 0.5f); break;
        case PendingControl::reverb: result = session.sound_reverb(static_cast<unsigned>(slot), 100); break;
    }
    check(result == a::Error::none, "pre-descriptor control remains an ordinary ignored request");
    a::TaskView initial;
    check(session.build(initial) == a::Error::none, "pending-volume producer publishes bootstrap");
    cpu_complete(session, initial);
    std::vector<std::vector<std::uint8_t>> commands;
    commands.reserve(4);
    std::uint64_t tick = 0;
    for (; tick < 4;) {
        ++tick;
        check(session.retrace(tick, tick * 1000000000ull / 60) == a::Error::none &&
              session.submit() == a::Error::none, "pending-volume source clock advances");
        a::TaskView task;
        check(session.build(task) == a::Error::none, "pending-volume source command production succeeds");
        if (task.token.serial == 0) continue;
        auto& bytes = commands.emplace_back(task.command_bytes);
        const auto* ram = reinterpret_cast<const std::uint8_t*>(session.service().rdram_words().data());
        for (std::uint32_t i = 0; i < task.command_bytes; ++i)
            bytes[i] = ram[(task.command_address + i) ^ 3u];
        cpu_complete(session, task);
        check(session.submit() == a::Error::none, "pending-volume producer retains checked PCM ownership");
    }
    check(session.stop() == a::Error::none, "pending-volume source requests retirement");
    for (unsigned i = 0; i < 20 && session.state() != g::Session::State::draining; ++i) {
        ++tick;
        if (!cpu_tick(session, tick, tick * 1000000000ull / 60)) return commands;
    }
    check(session.state() == g::Session::State::draining && session.service().voices_retired(),
          "pending-volume producer retires all command, voice and PCM owners");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none, "pending-volume checked consumer finishes");
    return commands;
}

void unbound_controls_preserve_pending_sound() {
    const auto baseline = pending_sound_commands(PendingControl::none);
    check(baseline == pending_sound_commands(PendingControl::volume),
          "unbound volume cannot alter pending producer commands");
    check(baseline == pending_sound_commands(PendingControl::pan),
          "unbound pan cannot alter pending producer commands");
    check(baseline == pending_sound_commands(PendingControl::pitch),
          "unbound pitch cannot alter pending producer commands");
    check(baseline == pending_sound_commands(PendingControl::reverb),
          "unbound reverb cannot alter pending producer commands");
}

void unbound_priority_preserves_steal_order() {
    Consumer sink;
    auto made = make(sink);
    if (!made) { check(false, "unbound-priority owner initializes"); return; }
    auto& session = *made.session;
    int slot = -1;
    for (unsigned i = 0; i < g::sound_slots; ++i)
        check(session.play_sound(0, {}, slot) == a::Error::none && slot == static_cast<int>(i),
              "priority fixture queues equal-priority sounds");
    check(session.sound_priority(g::sound_slots - 1, 1) == a::Error::none,
          "unbound priority request is ordinary");
    const auto old_request = session.sound_request_serial(0);
    check(session.play_sound(0, {}, slot) == a::Error::none && slot == 0,
          "unbound priority cannot redirect stealing from the oldest equal-priority sound");
    const auto new_request = session.sound_request_serial(0);
    check(old_request != 0 && new_request != 0 && new_request != old_request && session.playing_sound(0) == 0,
          "pre-bind replacement changes identity without retiring a descriptor or clearing the GAME marker");
    check(session.stop_sounds() == a::Error::none && session.playing_sound(0) == -1 &&
          session.sound_request_serial(0) == 0, "explicit stop clears a pre-bind replacement");
}

void readiness_and_failure() {
    Consumer sink;
    auto missing_reset = sink.executor();
    missing_reset.reset = nullptr;
    const std::array sections{a::effects::Section{0, 160, 1000, -1000, 2000}};
    const auto invalid = g::Session::create(resources(), {a::effects::Routing::network, 512, sections},
                                            sink.output(), missing_reset);
    check(invalid.error == a::Error::invalid_parameter && !invalid.session && sink.borrowed == nullptr,
          "missing required reset cannot start the executor borrower");
    sink.rate = 32000;
    check(!make(sink), "wrong checked source format cannot announce initialization ready");
    sink.rate = g::source_rate; sink.state = g::Output::State::failed;
    check(!make(sink), "failed output cannot announce initialization ready");
    sink.state = g::Output::State::ready; sink.fail_initialize = true;
    check(!make(sink) && sink.retirements == 1 && sink.borrowed == nullptr,
          "partially initialized executor failure unwinds borrower before service storage");
    sink.fail_initialize = false;
    sink.state = g::Output::State::ready;
    auto made = make(sink); check(bool(made), "real resources and all three calendars initialize");
    if (!made) return;
    auto& session = *made.session;
    a::TaskView task;
    check(session.build(task) == a::Error::none && task.frame_count == 640, "source bootstrap quota derives from 32006/60, sixteen alignment and eighty extra samples");
    const auto failed_epoch = session.source_frame_epoch();
    auto foreign = task.token; ++foreign.owner;
    check(session.complete(foreign, true) == a::Error::stale_task && session.service().has_lease(), "foreign completion cannot retire real task");
    check(session.complete(task.token, false) == a::Error::execution_failed &&
        session.state() == g::Session::State::failed && !session.initialization_ready(), "actual execution failure is terminal and revokes readiness");
    check(session.build(task) == a::Error::execution_failed, "failure wakes owner through retained concrete error, never fake completion");
    check(session.source_frame_epoch() == failed_epoch, "stale/failed completion and failed-state build leave the sampled epoch intact");
}
void stalled_retraces_preserve_task_and_pcm_ownership() {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "stall owner initializes"); return; }
    auto& s = *made.session;
    sink.observed_session = &s;
    auto& service = s.service();
    const auto* stable = service.rdram_words().data();
    std::uint64_t tick = 0;
    // Audio-only notifications: no GAME update or presentation between them.
    const auto retrace = [&] {
        const auto ns = tick * 1000000000ull / 60;
        return s.retrace(++tick, ns);
    };
    const auto idle = [&](std::uint64_t epoch) {
        a::TaskView task;
        return s.build(task) == a::Error::none && task.token.serial == 0 && s.source_frame_epoch() == epoch;
    };
    const auto build = [&](a::TaskView& task, std::uint64_t epoch, std::uint32_t quota) {
        const bool ok = s.build(task) == a::Error::none && task.token.serial == epoch &&
            task.service_id == epoch && s.source_frame_epoch() == epoch && task.frame_count == quota;
        check(ok, "one serviced notification builds the expected task, epoch and quota");
        return ok;
    };

    a::TaskView first, second, third, live;
    check(s.play_song(0, 0) == a::Error::none, "authored song queues before bootstrap");
    if (!build(first, 1, 640)) return;
    cpu_complete(s, first);
    check(retrace() == a::Error::none && s.submit() == a::Error::none && idle(1) &&
          sink.submissions == 0 && s.accepted_frames() == 0 && s.native_ai_frames() == 0 && service.has_lease(),
          "first retrace supplies no bootstrap PCM or invented AI credit");
    check(retrace() == a::Error::none && retrace() == a::Error::none && idle(1),
          "independent retraces coalesce without recycling the retained bootstrap");
    check(s.submit() == a::Error::none && !service.has_lease() && sink.submissions == 1 &&
          s.accepted_frames() == 640 && s.native_ai_frames() == 640 && s.source_frame_epoch() == 1,
          "only earned, fully accepted bootstrap PCM enters the AI head");

    if (!build(second, 2, 640)) return;
    s.high_quality(false);
    cpu_complete(s, second, true);
    check(s.submit() == a::Error::none && sink.submissions == 1 && service.has_lease(),
          "next task completion alone cannot transfer its PCM");
    // Free-running fractions from the empty AI intervals make the third delta
    // 534, not 533. A queued second buffer does not count as head occupancy.
    sink.limit = 0;
    check(retrace() == a::Error::none && s.native_ai_frames() == 106 &&
          s.submit() == a::Error::none && sink.accepted == 640 && service.has_lease(),
          "the first eligible mono offer transfers no samples while the consumer is blocked");
    s.high_quality(true);
    sink.limit = 1024;
    check(s.submit() == a::Error::none && s.native_ai_frames() == 106 && s.accepted_frames() == 1280,
          "fractional-source consumption leaves a 106-frame head and a separate pending buffer");
    constexpr std::array<std::int16_t, 4> stereo{-1, -4, 2, 5};
    check(std::equal(stereo.begin(), stereo.end(), sink.storage.begin() + first.frame_count * 2u),
          "switching to stereo after an empty mono offer restores the original channels");

    // The lagged zero yields 640; using the current 106 would already yield 528.
    if (!build(third, 3, 640)) return;
    const auto commands = service.rdram_words().subspan(third.command_address / 4u, third.command_bytes / 4u);
    const std::vector<std::uint32_t> published(commands.begin(), commands.end());
    std::uint32_t before = 0, tempo = 0;
    constexpr std::uint32_t staged_tempo = 768000;
    check(s.get_bgm_tempo(0, before) == a::Error::none && before != 0 && before != staged_tempo &&
          s.bgm_tempo(0, staged_tempo) == a::Error::none && retrace() == a::Error::none &&
          s.get_bgm_tempo(0, tempo) == a::Error::none && tempo == before && idle(3) &&
          std::equal(commands.begin(), commands.end(), published.begin()),
          "tempo staged during an executing task preserves its published command bytes and committed tempo");
    cpu_complete(s, third);
    check(s.native_ai_frames() == 213 && s.submit() == a::Error::none && !service.has_lease() &&
          s.accepted_frames() == 1920 && s.source_frame_epoch() == 3,
          "elapsed source time promotes the pending AI buffer; PCM transfer does not advance the epoch");

    // The next build uses the 106-frame sample and applies the staged tempo.
    if (!build(live, 4, 528)) return;
    check(s.get_bgm_tempo(0, tempo) == a::Error::none && tempo == staged_tempo &&
          s.restart() == a::Error::none && !s.initialization_ready(),
          "next admitted build applies the staged control; reset revokes readiness");
    check(retrace() == a::Error::none && s.native_ai_frames() == 319 &&
          s.submit() == a::Error::none && sink.submissions == 4 &&
          s.abandon_pcm() == a::Error::task_busy && service.has_lease() && idle(4) && sink.resets == 0,
          "reset cannot retire an executing task, even after another retrace opens its PCM gate");
    cpu_complete(s, live, true);
    s.high_quality(false);
    // The next 533-frame delta exhausts the old 319 frames before PCM acceptance.
    check(retrace() == a::Error::none && s.native_ai_frames() == 0,
          "the prior AI buffer runs out while the completed PCM is still leased");
    sink.limit = 7;
    check(s.submit() == a::Error::none && sink.offered_frames == 528 &&
          sink.accepted == 1927 && s.accepted_frames() == 1927 && service.has_lease(),
          "the terminal's seven-frame prefix is accepted while the remaining 521 frames stay owned");
    check(s.native_ai_frames() == 0, "a seven-frame prefix gives no AI credit before another retrace");
    s.high_quality(true);
    sink.limit = 0;
    check(retrace() == a::Error::none && s.submit() == a::Error::none && idle(4) &&
          s.native_ai_frames() == 0 && sink.offered_frames == 521 && s.accepted_frames() == 1927 &&
          service.has_lease() && !s.initialization_ready() && sink.finishes == 0 && sink.resets == 0 &&
          service.rdram_words().data() == stable && sink.borrowed == stable && sink.retirements == 0,
          "withheld suffix holds task RAM and blocks reset across source ticks without crediting partial PCM to AI");

    sink.limit = 1024;
    check(s.submit() == a::Error::none && sink.offered_frames == 521 &&
          sink.accepted == 2448 && s.accepted_frames() == 2448 && !service.has_lease() &&
          s.native_ai_frames() == 528 && s.source_frame_epoch() == 4 && !s.initialization_ready() && sink.resets == 0,
          "exact suffix acceptance releases the lease and credits one full AI buffer before reset");
    const auto submissions = sink.submissions;
    check(s.submit() == a::Error::none && sink.submissions == submissions,
          "retry after release never writes the old PCM again");
    bool ordered = true;
    for (std::size_t frame = 1; frame <= 528; ++frame) {
        const int n = static_cast<int>(frame);
        const int expected = n % 2 != 0 ? -(n + 1) : n + 1;
        const auto offset = (1920 + frame - 1) * 2;
        ordered &= sink.storage[offset] == expected && sink.storage[offset + 1] == expected;
    }
    check(ordered, "mono selected after RSP completion mixes the whole buffer even if stereo returns after the accepted prefix");

    // Stop/release callbacks must still run after the PCM fence clears.
    check(!service.voices_retired(), "the old song still owns a physical voice after PCM release");
    std::uint64_t accepted = 2448;
    for (std::uint64_t epoch = 5; epoch <= 20; ++epoch) {
        const bool clients_retired = service.voices_retired();
        a::TaskView task;
        const auto result = s.build(task);
        check(result == a::Error::none && task.token.owner == live.token.owner && task.token.serial == epoch &&
              task.service_id == epoch && s.source_frame_epoch() == epoch,
              "retirement and reset each preserve the task and service identity sequence");
        if (result != a::Error::none || !task.token.serial) return;
        const bool reset = s.initialization_ready();
        if (reset) {
            check(clients_retired && s.get_bgm_tempo(0, tempo) == a::Error::none && tempo == 0 &&
                  s.complete(live.token, true) == a::Error::stale_task && service.has_lease() &&
                  service.rdram_words().data() == stable && sink.borrowed == stable && sink.retirements == 0,
                  "only a retired old graph permits a fresh client epoch without freeing borrowed RAM");
            check(sink.resets == 1 && sink.reset_quiescent && sink.accepted_at_reset == accepted &&
                  sink.reset_epoch == task.service_id - 1,
                  "executor resets exactly once after all old PCM releases and before publishing the first fresh task");
        }
        cpu_complete(s, task);
        check(retrace() == a::Error::none, "next source notification opens the retirement task's PCM gate");
        if (reset) {
            constexpr std::uint32_t prefix = 5, accepted_on_failure = 3;
            const auto attempts = sink.submissions;
            sink.limit = prefix;
            accepted += prefix;
            check(s.submit() == a::Error::none && service.has_lease() && sink.submissions == attempts + 1 &&
                  sink.offered_frames == task.frame_count && sink.accepted == accepted && s.accepted_frames() == accepted,
                  "the reset epoch accepts a prefix while retaining the unaccepted PCM");
            sink.limit = accepted_on_failure;
            sink.fail_submit = true;
            accepted += accepted_on_failure;
            check(s.submit() == a::Error::output_failed && s.submit() == a::Error::output_failed &&
                  s.state() == g::Session::State::failed && service.has_lease() && sink.submissions == attempts + 2 &&
                  sink.offered_frames == task.frame_count - prefix && sink.accepted == accepted &&
                  s.accepted_frames() == accepted,
                  "terminal failure offers only the suffix, counts its accepted frames and never retries");
            check(s.abandon_pcm() == a::Error::none && !service.has_lease() && s.accepted_frames() == accepted &&
                  s.state() == g::Session::State::failed && sink.finishes == 0 && sink.retirements == 0,
                  "explicit abort discards only unaccepted PCM, never pretending to finish or drain the endpoint");
            made.session.reset();
            check(sink.retirements == 1 && sink.borrowed == nullptr && sink.resets == 1,
                  "the Session owner retires its executor after explicit PCM retirement without another reset");
            return;
        }
        accepted += task.frame_count;
        check(s.submit() == a::Error::none && !service.has_lease() && s.accepted_frames() == accepted &&
              sink.accepted == accepted && s.source_frame_epoch() == epoch && sink.finishes == 0 && sink.resets == 0,
              "retirement task transfers exactly its quota before another build, without issuing drain or resetting the executor");
    }
    check(false, "reset completes within sixteen independent retirement retraces");
}
void rainbow_mix_survives_output_backpressure(bool flute) {
    Consumer sink;
    sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "Rainbow mix fixture initializes"); return; }
    auto& session = *made.session;
    check(session.play_song(0, 0) == a::Error::none, "main music enters normal playback");
    std::uint64_t tick = 0;
    const auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 16666667); };
    for (unsigned i = 0; i < 6; ++i) if (!step()) return;
    sink.limit = 0;
    if (!step()) return;
    const auto before = session.accepted_frames();
    const auto epoch = session.source_frame_epoch();
    check(before != 0 && session.service().has_lease(), "a completed playable PCM block is retained after sink backpressure");
    constexpr std::array<std::uint8_t, 13> melody{0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15};
    constexpr std::array<std::uint8_t, 3> muted{9, 10, 11};
    constexpr std::uint32_t no_flute_tempo = 480000;
    const unsigned updates = flute ? 24u : 96u;
    for (unsigned update = 0; update < updates; ++update) {
        auto error = flute ? session.bgm_volume(0, 0x7f00) : session.bgm_tempo(0, no_flute_tempo);
        const auto value = static_cast<std::int8_t>((update % 24u) * 4u);
        for (const auto channel : melody)
            if (error == a::Error::none) error = session.bgm_channel_volume(0, channel, value);
        if (!flute) for (const auto channel : muted)
            if (error == a::Error::none) error = session.bgm_channel_volume(0, channel, 0);
        if (error != a::Error::none) {
            std::cerr << "Rainbow mix mode flute=" << flute << " failed on update " << int(update + 1)
                      << " event_capacity=" << (error == a::Error::event_capacity) << '\n';
            check(false, "Rainbow mix must not permanently fail a retained PCM session");
            session.abandon_pcm();
            return;
        }
        if (!step()) return;
        check(session.source_frame_epoch() == epoch && session.accepted_frames() == before,
              "continuous BGM controls do not advance the retained PCM owner");
    }
    sink.limit = 1024;
    check(session.submit() == a::Error::none && !session.service().has_lease() && session.accepted_frames() > before,
          "the retained block transfers when output resumes");
    const auto resumed = session.accepted_frames();
    check(session.submit() == a::Error::none && session.accepted_frames() == resumed,
          "the resumed BGM request never accepts the retained block twice");
    if (!step()) return;
    check(session.source_frame_epoch() > epoch && session.state() == g::Session::State::ready,
          "main music continues producing audio with all pending channel targets after the stall");
    if (!flute) {
        std::uint32_t tempo = 0;
        check(session.get_bgm_tempo(0, tempo) == a::Error::none && tempo == no_flute_tempo,
              "the first resumed callback applies the tempo requested throughout the stall");
    }
    check(session.stop() == a::Error::none, "resumed mix accepts a normal stop");
    for (unsigned i = 0; i < 16 && session.state() != g::Session::State::draining; ++i)
        if (!step()) return;
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none && session.state() == g::Session::State::drained && sink.finishes == 1,
          "resumed BGM closes the normal checked output without abandoning PCM");
}

void scene_bgm_resets_survive_output_backpressure() {
    Consumer sink;
    sink.limit = 1024;
    auto made = make_flute(sink);
    if (!made) { check(false, "scene music fixture initializes"); return; }
    auto& session = *made.session;
    check(session.play_song(0, 0) == a::Error::none, "course music is requested before the stall");
    std::uint64_t tick = 0;
    const auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 16666667); };
    if (!step()) return;
    sink.limit = 0;
    if (!step()) return;
    const auto held_epoch = session.source_frame_epoch();
    const auto accepted = session.accepted_frames();
    check(session.service().has_lease(), "scene transitions begin with completed PCM still owned");
    for (std::uint32_t scene = 0; scene < 24; ++scene) {
        auto error = session.bgm_extra_reverb(0, static_cast<std::int8_t>(-static_cast<int>(scene)));
        if (error == a::Error::none) error = session.bgm_volume(0, 0x7f00);
        for (std::uint8_t channel = 0; error == a::Error::none && channel < 16; ++channel)
            error = session.bgm_channel_volume(0, channel, -1);
        if (error != a::Error::none) {
            std::cerr << "Scene BGM reset " << scene + 1 << " failed: event_capacity="
                      << (error == a::Error::event_capacity) << '\n';
            check(false, "scene resets must not fail a recoverable audio stall");
            session.abandon_pcm();
            return;
        }
        error = session.play_song(0, scene % static_cast<std::uint32_t>(flute_tempos.size()));
        check(error == a::Error::none, "an ordinary scene can request its music while output is blocked");
        if (error != a::Error::none || !step()) return;
        check(session.source_frame_epoch() == held_epoch && session.accepted_frames() == accepted,
              "scene BGM requests leave retained PCM and its cursor untouched");
    }
    sink.limit = 1024;
    check(session.submit() == a::Error::none && !session.service().has_lease() &&
          session.accepted_frames() > accepted &&
          session.accepted_frames() == accepted + sink.offered_frames,
          "the original PCM transfers once when output resumes");
    const auto resumed = session.accepted_frames();
    check(session.submit() == a::Error::none && session.accepted_frames() == resumed,
          "the resumed scene cannot accept the retained block twice");
    std::uint32_t tempo = 0;
    for (unsigned i = 0; i < 16 && tempo != flute_tempos.back(); ++i) {
        if (!step()) return;
        check(session.get_bgm_tempo(0, tempo) == a::Error::none, "read the resumed sequence tempo");
    }
    check(tempo == flute_tempos.back() && session.state() == g::Session::State::ready &&
          session.source_frame_epoch() > held_epoch, "the last scene's requested song actually plays after the stall");
}

void paired_sound_ramps_survive_output_backpressure() {
    Consumer sink;
    sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "paired SFX fixture initializes"); return; }
    auto& session = *made.session;
    int slot = -1;
    if (session.play_sound(0, {}, slot) != a::Error::none || slot < 0) {
        check(false, "paired ramps acquire a playback subject"); return;
    }
    const auto voice = static_cast<unsigned>(slot);
    std::uint64_t tick = 0;
    const auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 16666667); };
    for (unsigned i = 0; i < 6; ++i) if (!step()) return;
    sink.limit = 0;
    if (!step()) return;
    const auto before = session.accepted_frames();
    const auto epoch = session.source_frame_epoch();
    const auto request = session.sound_request_serial(voice);
    check(session.service().has_lease() && request != 0, "both ramps target a live SFX while output retains a block");
    for (unsigned i = 0; i < 200; ++i) {
        if (session.sound_volume(voice, 0x7000u - i * 120u) != a::Error::none ||
            session.sound_pan(voice, 44u + i * 30u / 199u) != a::Error::none) {
            check(false, "overlapping authored gain and pan targets must not exhaust SFX events");
            session.abandon_pcm(); return;
        }
        if (!step()) return;
    }
    check(session.source_frame_epoch() == epoch && session.accepted_frames() == before &&
          session.sound_request_serial(voice) == request, "paired ramps preserve the original playback and PCM lease");
    check(session.stop_sound(voice) == a::Error::none, "a discrete Stop still fits after the paired ramps");
    sink.limit = 1024;
    if (!step()) return;
    check(session.source_frame_epoch() > epoch && session.accepted_frames() > before &&
          session.sound_request_serial(voice) == 0, "queued Stop and held PCM retire in the normal resume path");
}

void global_sound_fade_survives_output_backpressure(bool current_only, bool warm) {
    Consumer sink;
    sink.limit = 1024;
    auto made = make(sink);
    if (!made) { check(false, "global SFX mix fixture initializes"); return; }
    auto& session = *made.session;
    constexpr std::uint8_t base_reverb = 19, high_reverb = 88, final_reverb = 47;
    std::array<std::uint64_t, g::sound_slots> requests{};
    for (unsigned voice = 0; voice < requests.size(); ++voice) {
        int slot = -1;
        const auto reverb = voice + 1 == requests.size() ? high_reverb : base_reverb;
        if (session.play_sound(0, {.reverb = reverb}, slot) != a::Error::none || slot != static_cast<int>(voice)) {
            check(false, "global SFX mix requests all ten source voices"); return;
        }
        requests[voice] = session.sound_request_serial(voice);
    }

    std::uint64_t tick = 0;
    const auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 16666667); };
    if (warm) {
        for (unsigned i = 0; i < 6; ++i) if (!step()) return;
        ++tick;
        if (session.retrace(tick, tick * 16666667) != a::Error::none || session.submit() != a::Error::none) {
            check(false, "warm SFX transfers preceding PCM before taking the held lease"); return;
        }
    }
    // Cold bootstrap builds before any retrace. The first retrace publishes the
    // ten Starts behind this completed PCM lease, without a renderer callback.
    a::TaskView held;
    if (session.build(held) != a::Error::none || held.token.serial == 0) {
        check(false, "global SFX mix builds the original PCM task"); return;
    }
    cpu_complete(session, held, true);
    sink.limit = 0;
    const auto before = session.accepted_frames();
    const auto epoch = session.source_frame_epoch();
    if (!step() || !step()) return;
    check(session.service().has_lease() && session.source_frame_epoch() == epoch &&
          session.accepted_frames() == before && sink.offered_frames == held.frame_count,
          "global SFX controls start with completed PCM blocked at the consumer");

    constexpr unsigned resets = 6;
    constexpr auto twists = a::sfx::SoundPlayer::event_capacity + 1;
    for (std::size_t i = 0; i < resets + twists; ++i) {
        const bool reset = i < resets;
        const bool last = i + 1 == resets + twists;
        const std::uint8_t reverb = reset ? 0 : last ? final_reverb : i % 2 == 0 ? 13 : 29;
        const std::uint8_t volume = reset ? 127 : last ? 93 : i % 2 == 0 ? 36 : 109;
        // Ordinary scene resets are persistent; exercise both modes for the
        // changing mix after those six real reverb/volume pairs.
        const auto reverb_error = session.global_sound_reverb(reverb, !reset && current_only);
        const auto error = reverb_error == a::Error::none
            ? session.global_sound_volume(volume, !reset && current_only) : reverb_error;
        if (error != a::Error::none) {
            std::cerr << "global SFX " << (reset ? "scene reset " : "mix update ") << (reset ? i + 1 : i + 1 - resets)
                      << " warm=" << warm << " current_only=" << current_only
                      << " control=" << (reverb_error == a::Error::none ? "volume" : "reverb")
                      << " event_capacity=" << (error == a::Error::event_capacity) << '\n';
            check(false, "global SFX mix must not exhaust events while output is blocked");
            session.abandon_pcm(); return;
        }
        if (!step()) return;
    }
    bool same_requests = true;
    for (unsigned voice = 0; voice < requests.size(); ++voice)
        same_requests &= requests[voice] != 0 && session.sound_request_serial(voice) == requests[voice];
    check(session.source_frame_epoch() == epoch && session.accepted_frames() == before &&
          session.service().has_lease() && same_requests,
          "scene mix updates preserve all playback requests and the original PCM lease");

    sink.limit = 1024;
    const auto submissions = sink.submissions;
    if (session.submit() != a::Error::none || session.service().has_lease() ||
        session.accepted_frames() != before + held.frame_count || sink.submissions != submissions + 1) {
        check(false, "the original PCM transfers completely when output resumes"); return;
    }
    const auto resumed = session.accepted_frames();
    check(sink.storage[before * 2] == -1 && sink.storage[before * 2 + 1] == -4 &&
          session.submit() == a::Error::none && session.accepted_frames() == resumed &&
          sink.submissions == submissions + 1,
          "the resume transfers the original stereo sentinels and never submits the retained block twice");
    check(session.service().voices_retired() == !warm,
          "before the resumed callback, cold starts remain parked and warm voices remain bound");

    a::TaskView task;
    if (session.build(task) != a::Error::none || task.token.serial == 0) {
        check(false, "the first resumed build runs the real SFX callbacks"); return;
    }
    // AUX SETVOL carries complementary dry/wet coefficients. Persistent
    // reverb adds the request's authored mix, saturating the final voice;
    // current-only overwrites both authored mixes.
    const auto table = f::coefficients().pan;
    const unsigned mix = current_only ? final_reverb : base_reverb + final_reverb;
    const auto words = session.service().rdram_words().subspan(task.command_address / 4, task.command_bytes / 4);
    unsigned aux = 0, effective = 0, saturated = 0;
    for (std::size_t word = 0; word + 1 < words.size(); word += 2) {
        if ((words[word] & 0xffff0000u) != 0x09080000u) continue;
        ++aux;
        const auto dry = words[word] & 65535u;
        const auto wet = words[word + 1];
        if (dry == table[mix] && wet == table[127 - mix]) ++effective;
        if (dry == table[127] && wet == table[0]) ++saturated;
    }
    check(aux == requests.size() && saturated == (current_only ? 0u : 1u) && effective + saturated == aux,
          "all resumed sources render only the last global reverb into real AUX commands");
    cpu_complete(session, task);
    ++tick;
    check(session.retrace(tick, tick * 16666667) == a::Error::none && session.submit() == a::Error::none &&
          session.source_frame_epoch() > epoch && session.accepted_frames() == resumed + task.frame_count &&
          session.state() == g::Session::State::ready && !session.service().voices_retired(),
          "resumed SFX renders and submits the next ordinary source block");
    check(session.stop() == a::Error::none, "global SFX mix accepts normal shutdown after resuming");
    for (unsigned i = 0; i < 16 && session.state() != g::Session::State::draining; ++i)
        if (!step()) return;
    check(session.state() == g::Session::State::draining && session.service().voices_retired() &&
          !session.service().has_lease(), "resumed voices and PCM retire before drain");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none && session.state() == g::Session::State::drained && sink.finishes == 1,
          "global SFX mix finishes an orderly drain after playback resumes");
}

void stop_restart_and_drain() {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink); if (!made) { check(false, "stop owner initializes"); return; }
    auto& s = *made.session;
    const auto* stable = s.service().rdram_words().data();
    int slot = -1;
    check(s.play_song(0, 0) == a::Error::none && s.play_song(1, 0) == a::Error::none &&
          s.play_sound(0, {}, slot) == a::Error::none && slot == 0, "two source song requests and genuine indexed SFX queue independently");
    check(s.bgm_volume(0, 32512) == a::Error::none && s.bgm_volume(1, 4096) == a::Error::none,
          "BGM contexts carry independent configured volume controls");
    for (std::uint64_t tick = 1; tick <= 4; ++tick) {
        check(s.retrace(tick, tick * 16666667) == a::Error::none, "startup source retrace");
        check(s.submit() == a::Error::none, "preceding source-buffer output gate transfers its retained PCM");
        a::TaskView task; check(s.build(task) == a::Error::none && task.token.serial != 0, "startup source state advances on service");
        cpu_complete(s, task); check(s.submit() == a::Error::none, "startup PCM ownership transfers");
    }
    check(s.bgm_playing(0) && s.bgm_playing(1), "both source request states reach playing, not one substituted song");
    const auto before_restart = s.source_frame_epoch();
    check(s.restart() == a::Error::none, "restart requests real client stop rather than synchronous heap clear");
    check(!s.initialization_ready(), "restart cannot announce ready while actual source release is pending");
    check(s.source_frame_epoch() == before_restart, "player/effects restart request neither resets nor advances the shared source epoch");
    unsigned retirement_tasks = 0;
    bool reset = false;
    for (std::uint64_t tick = 5; tick <= 40; ++tick) {
        check(s.retrace(tick, tick * 16666667) == a::Error::none, "release source retrace");
        check(s.submit() == a::Error::none, "release source-buffer acceptance progresses independently");
        const auto before_build = s.source_frame_epoch();
        a::TaskView task; check(s.build(task) == a::Error::none, "release/retirement task builds");
        check((task.token.serial != 0) == (s.source_frame_epoch() != before_build),
              "restart retirement changes the equality epoch exactly when a real task is built");
        if (task.token.serial != 0) {
            ++retirement_tasks;
            check(task.service_id == s.source_frame_epoch(), "recreated clients retain the same monotonic service identity domain");
            cpu_complete(s, task);
            check(s.submit() == a::Error::none, "release PCM transfers");
        }
        if (s.initialization_ready() && !s.bgm_playing(0) && s.playing_sound(0) < 0) { reset = true; break; }
    }
    check(reset && retirement_tasks >= 2 && s.service().rdram_words().data() == stable,
          "restart waits actual multi-task CSP stop release/physical retirement without repeatedly retargeting it");
    check(s.stop() == a::Error::none, "idle stop requests drain");
    for (std::uint64_t tick = 41; tick < 50 && s.state() != g::Session::State::draining; ++tick) {
        check(s.retrace(tick, tick * 16666667ull) == a::Error::none, "stop scheduler notification");
        check(s.submit() == a::Error::none, "stop keeps required final PCM acceptance alive");
        a::TaskView task; check(s.build(task) == a::Error::none, "stop retirement service progresses");
        if (task.token.serial != 0) cpu_complete(s, task);
    }
    check(s.state() == g::Session::State::draining && sink.finishes == 1 && s.service().voices_retired(),
          "retired source clients flush checked output exactly once");
    const auto drained_epoch = s.source_frame_epoch();
    a::TaskView absent;
    check(s.build(absent) == a::Error::none && absent.token.serial == 0 && s.source_frame_epoch() == drained_epoch,
          "draining no-work build neither creates a task nor advances the source epoch");
    check(s.poll_drain() == a::Error::none && s.state() == g::Session::State::draining, "pending actual output drain is not completion");
    sink.state = g::Output::State::drained;
    check(s.poll_drain() == a::Error::none && s.state() == g::Session::State::drained, "only checked downstream drain changes terminal state");
    check(s.source_frame_epoch() == drained_epoch, "checked downstream drain polling is not another source audio build");
}
void repeated_sfx_cancellation_preserves_owned_pcm() {
    Consumer sink;
    auto made = make(sink, 0);
    if (!made) { check(false, "SFX cancellation pressure fixture initializes"); return; }
    auto& session = *made.session;
    auto& service = session.service();
    for (unsigned i = 0; i < g::sound_slots; ++i) {
        int slot = -1;
        check(session.play_sound(0, {}, slot) == a::Error::none && slot == static_cast<int>(i),
              "fill every GAME SFX slot before starting audio");
    }

    a::TaskView candidate;
    const bool built = session.retrace(1, 0) == a::Error::none &&
        session.build(candidate) == a::Error::none && candidate.token.serial != 0;
    check(built, "the bootstrap task parks all ten native Starts for its successor");
    if (!built) return;
    cpu_complete(session, candidate, true);
    const bool held = session.retrace(2, 16666667) == a::Error::none &&
        session.submit() == a::Error::none && service.has_lease() &&
        sink.submissions == 1 && sink.offered_frames == candidate.frame_count && sink.accepted == 0;
    check(held, "a blocked consumer retains the completed candidate ahead of the Starts");
    if (!held) return;

    // Leave slot 0 as the only steal candidate, even after its GAME request
    // has been superseded. The parked Starts and Stop still own the descriptors.
    for (unsigned i = 1; i < g::sound_slots; ++i)
        check(session.sound_priority(i, 101) == a::Error::none, "protect the other parked slots from stealing");
    constexpr auto capacity = a::sfx::SoundPlayer::event_capacity;
    auto serial = session.sound_request_serial(0);
    for (std::size_t i = 0; i < capacity - g::sound_slots; ++i) {
        int slot = -1;
        const auto error = session.play_sound(0, {.pitch = 0.5f}, slot);
        const auto next = session.sound_request_serial(0);
        const bool replaced = error == a::Error::none && slot == 0 && next > serial;
        check(replaced, "each valid request supersedes the pending replacement on the same descriptor");
        if (!replaced) return;
        serial = next;
    }
    for (std::size_t i = 0; i <= capacity / g::sound_slots; ++i) {
        const bool stopped = session.stop_sounds() == a::Error::none;
        check(stopped, "repeated stop-all leaves room for genuine Stops behind the parked Starts");
        if (!stopped) return;
    }
    check(session.playing_sound(0) == -1 && session.sound_request_serial(0) == 0,
          "stop-all cancels the last pending replacement and clears the GAME marker");

    const bool stopping = session.stop() == a::Error::none && session.state() == g::Session::State::stopping;
    check(stopping, "genuine session Stop succeeds without releasing the blocked candidate");
    if (!stopping) return;
    a::TaskView blocked;
    check(session.build(blocked) == a::Error::none && blocked.token.serial == 0 &&
          session.source_frame_epoch() == candidate.service_id && service.has_lease() &&
          sink.accepted == 0 && sink.finishes == 0,
          "repeated cancellations cannot recycle the owned PCM or bypass the consumer");

    sink.limit = 1024;
    constexpr std::array<std::int16_t, 4> stereo{-1, -4, 2, 5};
    check(session.submit() == a::Error::none && !service.has_lease() &&
          sink.accepted == candidate.frame_count && session.accepted_frames() == sink.accepted &&
          std::equal(stereo.begin(), stereo.end(), sink.storage.begin()),
          "clearing pressure transfers the original completed candidate");
    check(session.submit() == a::Error::none && sink.submissions == 2,
          "the released candidate is not offered to the consumer again");

    for (std::uint64_t tick = 3; tick < 19 && session.state() != g::Session::State::draining; ++tick)
        if (!cpu_tick(session, tick, tick * 1000000000ull / 60)) return;
    check(session.state() == g::Session::State::draining && service.voices_retired() &&
          !service.has_lease() && sink.finishes == 1,
          "parked Stops retire the native voices before exactly one consumer finish");
    check(session.stop() == a::Error::none && session.poll_drain() == a::Error::none &&
          session.state() == g::Session::State::draining && sink.finishes == 1,
          "repeated Stop and pending drain polling do not finish the consumer again");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none && session.state() == g::Session::State::drained &&
          sink.finishes == 1, "only the checked consumer completes the drain");
}

bool flute_step(g::Session& session, std::uint64_t& tick) {
    ++tick;
    return cpu_tick(session, tick, tick * 1000000000ull / 60);
}
void flute_finish(g::Session& session, Consumer& sink, std::uint64_t& tick) {
    check(session.stop() == a::Error::none, "flute API fixture stops the real shared song/voice graph");
    for (unsigned i = 0; i < 16 && session.state() != g::Session::State::draining; ++i)
        if (!flute_step(session, tick)) return;
    check(session.state() == g::Session::State::draining && session.service().voices_retired() &&
          !session.service().has_lease(), "flute fixture retires actual native clients, physical voices and PCM owners");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none, "flute fixture finishes its checked owned CPU consumer");
}
void flute_cycle_and_reconstruction() {
    Consumer sink; sink.limit = 1024;
    auto made = make_flute(sink); if (!made) { check(false, "flute cycle fixture initializes"); return; }
    auto& session = *made.session;
    items::FluteState retained;
    items::Flute flute(session, retained);
    check(flute.command() == 0 && flute.state() == -1 && retained.song_index == 0 && !retained.playing,
          "initial source flag/index and equal zero timestamp are preserved");
    check(session.play_song(1, 0) == a::Error::none && flute.play() == a::Error::none,
          "flute main0 request coexists with an independent secondary music request");
    check(flute.command() == 5 && flute.state() == -1 && retained.playing && retained.song_index == 0 &&
          session.bgm_playing(0) && session.bgm_playing(1),
          "first play requests song1 without advancing index and reports pending BGM status, not audible readiness");
    const auto requested_epoch = session.source_frame_epoch();
    for (unsigned i = 0; i < 32; ++i)
        check(flute.state() == -1 && flute.command() == 5, "same-epoch gameplay polling cannot clear flute uncertainty");
    check(session.source_frame_epoch() == requested_epoch && retained.song_start_epoch == requested_epoch,
          "play/command/state calls neither invent a clock nor rewrite the captured source epoch");
    a::TaskView bootstrap;
    check(session.build(bootstrap) == a::Error::none && bootstrap.token.serial != 0 && flute.state() == 1,
          "actual bootstrap build changes equality epoch even before the requested sequence has bound");
    cpu_complete(session, bootstrap);
    const auto built_epoch = session.source_frame_epoch();
    a::TaskView absent;
    check(session.build(absent) == a::Error::none && absent.token.serial == 0 && flute.state() == 1 &&
          session.source_frame_epoch() == built_epoch, "no-work build cannot resample the flute timestamp");
    std::uint64_t tick = 0;
    if (!flute_step(session, tick)) return;
    const auto start_epoch = retained.song_start_epoch;
    {
        items::Flute reconstructed(session, retained);
        check(reconstructed.command() == 5 && reconstructed.state() == 1 && retained.song_index == 0 &&
              retained.playing && retained.song_start_epoch == start_epoch,
              "wrapper reconstruction preserves the caller's actual source lifetime instead of reinitializing Item globals");
    }
    constexpr std::array<std::int32_t, 3> indices{1, 2, 0};
    constexpr std::array<std::int32_t, 3> commands{6, 7, 5};
    for (std::size_t i = 0; i < indices.size(); ++i) {
        items::Flute reconstructed(session, retained);
        const auto epoch = session.source_frame_epoch();
        check(reconstructed.play() == a::Error::none && retained.song_index == indices[i] &&
              reconstructed.command() == commands[i] && reconstructed.state() == -1 &&
              retained.song_start_epoch == epoch && session.source_frame_epoch() == epoch,
              "already-playing source flag cycles 1/3/2 with commands5/6/7 and wraps without sampling another epoch");
        if (!flute_step(session, tick)) return;
        check(reconstructed.state() == 1 && session.bgm_playing(1),
              "source command cycling leaves the independent secondary BGM request unchanged");
    }
    check(flute.stop() == a::Error::none && flute.command() == 0 && flute.state() == -1 &&
          !retained.playing && retained.song_index == 0 && !session.bgm_playing(0) && session.bgm_playing(1),
          "source stop clears only flute main0, retains the current index and timestamps the request");
    if (!flute_step(session, tick)) return;
    check(flute.state() == 0, "next build reports real stopped request status, not lingering release voices or flute flag");
    {
        items::Flute reconstructed(session, retained);
        check(reconstructed.play() == a::Error::none && retained.song_index == 0 &&
              reconstructed.command() == 5 && reconstructed.state() == -1,
              "stop then reconstructed play restarts the current song without cycling");
        for (unsigned i = 0; i < 8; ++i) if (!flute_step(session, tick)) return;
        check(reconstructed.state() == 1,
              "retained-index restart reports the real main0 BGM request after source builds");
    }
    check(flute.stop() == a::Error::none, "retained wrapper remains bound to the same source state");
    flute_finish(session, sink, tick);
}
void flute_natural_completion_and_stopped_timestamp() {
    Consumer sink; sink.limit = 1024;
    auto made = make_flute(sink, true); if (!made) { check(false, "finite flute fixture initializes"); return; }
    auto& session = *made.session;
    items::FluteState retained;
    items::Flute flute(session, retained);
    check(flute.play() == a::Error::none, "finite source song1 starts");
    std::uint64_t tick = 0;
    for (unsigned song : {1u, 3u}) {
        bool bound = false;
        const auto start = retained.song_start_epoch;
        for (unsigned i = 0; i < 32 && session.bgm_playing(0); ++i) {
            if (!flute_step(session, tick)) return;
            bound |= !session.service().voices_retired();
        }
        check(bound && !session.bgm_playing(0) && flute.state() == 0 && retained.playing &&
              flute.command() == (song == 1 ? 5 : 6) && retained.song_start_epoch == start,
              "real compact sequence termination changes BGM state without rewriting source play flag, command or start epoch");
        if (song == 1) {
            items::Flute reconstructed(session, retained);
            check(reconstructed.command() == 5 && reconstructed.state() == 0 &&
                  reconstructed.play() == a::Error::none && retained.song_index == 1 &&
                  reconstructed.command() == 6 && reconstructed.state() == -1,
                  "naturally completed audio is still source-playing, so reconstructed play advances to song3");
        }
    }
    check(flute.stop() == a::Error::none && !retained.playing && flute.command() == 0 && flute.state() == -1,
          "source stop timestamps even after the native sequence has already completed");
    if (!flute_step(session, tick)) return;
    check(flute.state() == 0, "a subsequent real audio build releases stopped-source uncertainty");
    const auto before_stop = retained.song_start_epoch;
    const auto current = session.source_frame_epoch();
    check(flute.stop() == a::Error::none && retained.song_start_epoch == current &&
          retained.song_start_epoch != before_stop && flute.state() == -1 && !retained.playing,
          "already-stopped stop captures the new current epoch rather than becoming an untimestamped no-op");
    check(session.play_song(0, 0) == a::Error::none && flute.stop() == a::Error::none &&
          session.bgm_playing(0) && flute.command() == 0 && flute.state() == -1,
          "already-stopped flute never stops unrelated main0 music, but still timestamps every stop");
    if (!flute_step(session, tick)) return;
    check(flute.state() == 1 && !retained.playing && flute.command() == 0,
          "state after a new epoch is real main0 BGM status, independent of the source flute-playing flag");
    if (!flute_step(session, tick)) return;
    flute_finish(session, sink, tick);
}
void flute_checked_audio_errors() {
    Consumer missing_sink; missing_sink.limit = 1024;
    auto missing = make(missing_sink);
    if (!missing) { check(false, "missing-song admission fixture initializes"); return; }
    items::FluteState missing_state;
    items::Flute missing_flute(*missing.session, missing_state);
    check(missing_flute.play() == a::Error::invalid_parameter && !missing_state.playing &&
          missing_state.song_index == 0 && missing_state.song_start_epoch == 0 && missing_flute.command() == 0,
          "missing real song1 reports admission error instead of fabricating successful flute playback");
    Consumer failed_sink; failed_sink.limit = 1024;
    auto failed = make_flute(failed_sink);
    if (!failed) { check(false, "failed-audio flute fixture initializes"); return; }
    auto& session = *failed.session;
    items::FluteState retained;
    items::Flute flute(session, retained);
    check(flute.play() == a::Error::none, "flute error fixture first admits a real source request");
    const auto start = retained.song_start_epoch;
    a::TaskView task; check(session.build(task) == a::Error::none, "flute error fixture owns a real audio task");
    const auto epoch = session.source_frame_epoch();
    check(session.complete(task.token, false) == a::Error::execution_failed &&
          flute.stop() == a::Error::invalid_state && retained.playing && retained.song_start_epoch == start,
          "failed real audio stop propagates its error before publishing source stop success");
    check(flute.play() == a::Error::invalid_state && retained.song_index == 1 &&
          retained.song_start_epoch == start && session.source_frame_epoch() == epoch,
          "failed play preserves source's index-before-stop prefix without inventing a timestamp or successful audio request");
    std::uint64_t tick = 0;
    flute_finish(*missing.session, missing_sink, tick);
}
void source_epoch_admission_and_equal_timestamps() {
    for (bool executor_failure : {false, true}) {
        Consumer sink;
        auto made = make(sink);
        if (!made) { check(false, "source admission fixture initializes before endpoint failure"); return; }
        if (executor_failure) sink.fail_initialize = true;
        else sink.state = g::Output::State::failed;
        a::TaskView task;
        const auto expected = executor_failure ? a::Error::execution_failed : a::Error::output_failed;
        check(made.session->build(task) == expected && task.token.serial == 0 &&
              made.session->source_frame_epoch() == 0,
              "lost actual executor/output admission fails before publishing any source-frame epoch");
    }
    Consumer sink; sink.limit = 1024;
    auto made = make(sink); if (!made) { check(false, "equal timestamp source fixture initializes"); return; }
    auto& session = *made.session;
    a::TaskView initial;
    check(session.build(initial) == a::Error::none && initial.token.serial != 0, "equal timestamp fixture publishes actual bootstrap");
    const auto initial_epoch = session.source_frame_epoch();
    cpu_complete(session, initial);
    constexpr std::uint64_t timestamp = 9000;
    check(session.retrace(7, timestamp) == a::Error::none && session.submit() == a::Error::none &&
          session.service().has_lease() && session.retrace(13, timestamp) == a::Error::none &&
          session.submit() == a::Error::none && !session.service().has_lease() &&
          session.source_frame_epoch() == initial_epoch,
          "equal monotonic timestamps with distinct real retraces release gated PCM without sampling another source epoch");
    a::TaskView next;
    check(session.build(next) == a::Error::none && next.token.serial != 0 &&
          session.source_frame_epoch() != initial_epoch && next.service_id == session.source_frame_epoch(),
          "a distinct admitted build has a distinct equality epoch even at the same host timestamp; no OSTime value is claimed");
    cpu_complete(session, next);
    const auto next_epoch = session.source_frame_epoch();
    check(session.stop() == a::Error::none && session.source_frame_epoch() == next_epoch,
          "stop requests do not create audio frame time");
    std::uint64_t ordinal = 13, ns = timestamp;
    for (unsigned i = 0; i < 16 && session.state() != g::Session::State::draining; ++i) {
        ns += 16666667;
        if (!cpu_tick(session, ++ordinal, ns)) return;
    }
    check(session.state() == g::Session::State::draining && !session.service().has_lease(),
          "equal-timestamp fixture subsequently retires through actual source builds and owned PCM acceptance");
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none, "equal-timestamp checked source consumer completes drain");
}
void effects_reset_atomicity() {
    f::Fixture fixture; auto bank = fixture.decode(); const std::array owners{bank.asset};
    auto made = a::AudioService::create(owners, {32006}, f::coefficients(), {a::effects::Routing::direct});
    if (!made) { check(false, "effects reset owner creates"); return; }
    auto& s = *made.service;
    const auto* stable = s.rdram_words().data();
    a::PlayerId player;
    check(s.add_sound_player({}, player) == a::Error::none, "pre-reset registration exists");
    const auto before = std::vector<std::uint32_t>(s.rdram_words().begin(), s.rdram_words().end());
    const std::array invalid{a::effects::Section{0, 160, 0, 0, 0, {}, a::effects::Chorus{std::numeric_limits<std::uint32_t>::max(), 0}}};
    check(s.reset({a::effects::Routing::network, 512, invalid}) == a::Error::invalid_parameter &&
          std::equal(before.begin(), before.end(), s.rdram_words().begin()), "rate-specific chorus rejection is atomic across entire stable RAM");
    a::SoundId id; s.sound_id(f::selected(bank.asset), id); a::sfx::SoundHandle sound;
    check(s.player(player).stage_start(id, {}, sound) == a::Error::none, "invalid reset preserved live player capability");
    a::TaskView task; check(s.build({1, 0, 16}, task) == a::Error::none, "pre-reset task builds");
    const std::array valid{a::effects::Section{0, 160, 8192, -4096, 16384}};
    check(s.reset({a::effects::Routing::network, 512, valid}) == a::Error::task_busy, "executing lease fences even valid recreation");
    a::PcmView pcm; s.complete(task.token, true, pcm);
    check(s.reset({a::effects::Routing::network, 512, valid}) == a::Error::task_busy, "completed PCM lease still fences recreation");
    s.release(pcm.token);
    check(s.reset({a::effects::Routing::network, 512, valid}) == a::Error::none && s.rdram_words().data() == stable &&
          s.player(player).stage_stop(sound) == a::Error::stale_handle, "valid effects recreation resets registrations without changing stable RAM");
    a::TaskView next; check(s.build({1, 0, 160}, next) == a::Error::none && next.token.serial > task.token.serial &&
        s.release(task.token) == a::Error::stale_task, "effects recreation preserves task identity monotonicity");
    s.complete(next.token, true, pcm); s.release(pcm.token);
    check(s.voices_retired(), "recreated empty graph has no pending physical owner after real lease retirement");
}
void overflowing_pitch_preserves_playing_sounds() {
    Consumer sink; sink.limit = 1024;
    auto made = make(sink, 65536);
    if (!made) { check(false, "long-envelope SFX fixture creates"); return; }
    auto& session = *made.session;
    std::array<std::uint64_t, g::sound_slots> owners{};
    for (unsigned i = 0; i < owners.size(); ++i) {
        int slot = -1;
        check(session.play_sound(0, {}, slot) == a::Error::none && slot == static_cast<int>(i),
              "reserve every facade slot with a valid pitch");
        owners[i] = session.sound_request_serial(i);
    }
    std::uint64_t tick = 0;
    auto step = [&] { ++tick; return cpu_tick(session, tick, tick * 1000000000ull / 60); };
    if (!step() || !step()) return;
    check(!session.service().voices_retired(), "full SFX fixture has live native playback");

    // 65,536 / (1 / 32,768) needs one more microsecond than INT32_MAX.
    constexpr float tiny_pitch = 1.0f / 32768.0f;
    int slot = -1;
    check(session.play_sound(0, {.pitch = tiny_pitch}, slot) == a::Error::invalid_parameter && slot == -1,
          "an unrepresentable start cannot steal an existing live sound");
    bool unchanged = true;
    for (unsigned i = 0; i < owners.size(); ++i)
        unchanged &= owners[i] != 0 && session.sound_request_serial(i) == owners[i];
    check(unchanged, "rejecting the deferred start preserves every live sound owner");
    check(session.sound_pitch(0, tiny_pitch) == a::Error::invalid_parameter &&
          session.state() == g::Session::State::ready,
          "rejecting an unrepresentable live pitch does not poison the session");

    check(session.sound_pitch(0, 0.5f) == a::Error::none &&
          session.play_sound(0, {}, slot) == a::Error::none && slot == 0,
          "valid edits and same-priority replacement still operate after both rejections");
    for (unsigned i = 0; i < 12; ++i)
        if (!step()) return;
    check(session.stop() == a::Error::none, "the same audio session still accepts Stop");
    for (unsigned i = 0; i < 16 && session.state() != g::Session::State::draining; ++i)
        if (!step()) return;
    sink.state = g::Output::State::drained;
    check(session.poll_drain() == a::Error::none && session.state() == g::Session::State::drained &&
          session.service().voices_retired() && sink.finishes == 1,
          "owned voices and output drain after the invalid requests");
}

void live_priority_steal_retirement() {
    f::Fixture fixture; auto bank = fixture.decode(); const std::array owners{bank.asset};
    auto made = a::AudioService::create(owners, {32006, 1, 42}, f::coefficients(), {a::effects::Routing::direct});
    if (!made) { check(false, "priority owner creates"); return; }
    auto& s = *made.service; a::PlayerId id; a::sfx::Config config; config.max_sounds = 3;
    check(s.add_sound_player(config, id) == a::Error::none, "priority player registers");
    auto player = s.player(id); a::SoundId sound; s.sound_id(f::selected(bank.asset), sound);
    a::sfx::SoundHandle first, second, third;
    player.stage_start(sound, {}, first); player.set_priority(first, 100); player.stage();
    a::TaskView task; a::PcmView pcm;
    s.build({1, 0, 16}, task); s.complete(task.token, true, pcm); s.release(pcm.token);
    check(player.set_priority(first, 1) == a::Error::none, "live priority lowers actual native allocation owner");
    player.stage_start(sound, {}, second); player.set_priority(second, 50); player.stage();
    s.build({2, 0, 640}, task); s.complete(task.token, true, pcm); s.release(pcm.token);
    a::sfx::Status one, two;
    player.status(first, one); player.status(second, two);
    check(!one.bound && two.bound && !s.voices_retired(), "lowered live priority enables genuine steal and new physical binding");
    player.stage_stop(first); player.stage_stop(second); player.stage();
    for (std::uint64_t serial = 3; serial < 12 && !s.voices_retired(); ++serial) {
        s.build({serial, 0, 640}, task); s.complete(task.token, true, pcm);
        check(!s.voices_retired(), "completed PCM lease remains a real retirement fence"); s.release(pcm.token);
    }
    check(s.voices_retired(), "all stolen/releasing DSP owners and pending events retire through actual service progression");
    check(player.set_priority(first, 127) == a::Error::stale_handle, "retired sound priority cannot mutate replacement playback");
    check(player.stage_start(sound, {}, third) == a::Error::none && third.generation != first.generation,
          "reused sound slot receives independent playback identity");
}
}
int main() {
    readiness_and_failure(); stalled_retraces_preserve_task_and_pcm_ownership(); stop_restart_and_drain();
    rainbow_mix_survives_output_backpressure(false); rainbow_mix_survives_output_backpressure(true);
    scene_bgm_resets_survive_output_backpressure();
    paired_sound_ramps_survive_output_backpressure();
    global_sound_fade_survives_output_backpressure(false, false); global_sound_fade_survives_output_backpressure(true, false);
    global_sound_fade_survives_output_backpressure(false, true); global_sound_fade_survives_output_backpressure(true, true);
    repeated_sfx_cancellation_preserves_owned_pcm();
    tempo_follows_the_requested_song(); tempo_checks_a_published_binding_after_cancellation();
    stop_retargets_the_natural_release();
    local_bootstrap_and_first_update(false); local_bootstrap_and_first_update(true);
    reordered_sfx_descriptor_reuse();
    absent_sound_and_idle_aging(); unbound_controls_preserve_pending_sound();
    unbound_priority_preserves_steal_order();
    flute_cycle_and_reconstruction(); flute_natural_completion_and_stopped_timestamp(); flute_checked_audio_errors();
    source_epoch_admission_and_equal_timestamps();
    effects_reset_atomicity(); overflowing_pitch_preserves_playing_sounds(); live_priority_steal_retirement();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

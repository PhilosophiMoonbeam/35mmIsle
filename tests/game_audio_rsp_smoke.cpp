#include "game_audio.hpp"
#include "actual_audio_driver.hpp"
#include "audio_effects_internal.hpp"
#include "audio_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace g = isle::game_audio;
namespace a = isle::audio;
namespace {
void require(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
void require(a::Error error, const char* text) { require(error == a::Error::none, text); }
std::array<a::effects::PoleFilter, 3> poles(const std::filesystem::path& path) {
    std::array<std::byte, 114> wire{};
    std::ifstream in(path, std::ios::binary);
    require(bool(in.read(reinterpret_cast<char*>(wire.data()), wire.size())), "private three-book numeric input is truncated");
    require(in.peek() == std::char_traits<char>::eof(), "private numeric input has trailing bytes");
    std::array<a::effects::PoleFilter, 3> result{};
    require(g::decode_startup_poles(wire, result), "private numeric input has wrong parameter identity/order");
    return result;
}
struct Run {
    std::vector<std::int16_t> samples;
    std::vector<std::uint32_t> quotas;
    std::uint64_t tasks = 0, reads = 0, writes = 0;
};
Run run(const isle::rom::Snapshot& snapshot, const g::Resources& resources, a::effects::Config effects,
        unsigned isolated_mute, bool controls) {
    isle::private_audio::Capture capture;
    isle::private_audio::Execution execution{snapshot, nullptr, {}};
    auto made = g::Session::create(resources, effects, capture.output(), execution.executor());
    require(bool(made), "startup resource/three-calendar/effects/output initialization failed");
    auto& session = *made.session;
    auto words = session.service().rdram_words();
    const auto* stable = words.data();
    Run result;
    result.quotas.reserve(512);
    int rain = -1;
    require(session.bgm_volume(0, isolated_mute == 1 ? 0 : 0x7f00), "intro player0 volume failed");
    require(session.bgm_volume(1, isolated_mute == 2 ? 0 : 0x1000), "intro player1 volume failed");
    require(session.play_song(0, 0x19), "actual intro song19 request failed");
    require(session.play_song(1, 0x14), "actual intro song14 request failed");
    require(session.play_sound(0x2c, {static_cast<std::uint16_t>(isolated_mute == 3 ? 0 : 0x2000), 64, 30, 1.0f}, rain), "actual intro SFX2C request failed");
    require(rain >= 0, "actual SFX2C has no logical sound slot");
    auto execute = [&](const a::TaskView& built) {
        const auto actual = isle::private_audio::execute(session,execution,built);
        ++result.tasks; result.reads += actual.dma_reads; result.writes += actual.dma_writes;
        result.quotas.push_back(built.frame_count);
        require(session.submit(), "owned actual PCM capture acceptance failed");
        require(session.service().has_lease(), "source output gate did not retain the actual completed PCM owner");
    };
    // Source builds once before waiting for its first queued scheduler tick.
    a::TaskView initial; require(session.build(initial), "initial source build failed");
    require(initial.token.serial != 0 && initial.frame_count == 640, "source-derived bootstrap quota was not640");
    execute(initial);
    require(capture.used == 0 && session.accepted_frames() == 0 && session.native_ai_frames() == 0,
            "source bootstrap invented accepted PCM or AI occupancy before first retrace");
    bool requested_stop = false;
    bool reset_requested = false, reset_complete = !controls;
    std::uint64_t stop_tick = controls ? 0 : 210;
    for (std::uint64_t tick = 1; tick <= 500; ++tick) {
        require(session.retrace(tick, tick * 1000000000ull / 60), "independent source scheduler retrace failed");
        require(session.submit(), "source-gated previous PCM capture acceptance failed");
        if (tick == 1) require(capture.used == 0 && session.native_ai_frames() == 0,
                               "first source retrace did not preserve zero-count bootstrap buffer0");
        if (tick == 2) require(capture.used == initial.frame_count * 2 && !session.service().has_lease(),
                               "first actual PCM was not accepted exactly at second source retrace");
        if (controls && tick == 50) {
            require(session.bgm_volume(1, 0x6400, 60), "source smooth player1 volume failed");
            require(session.sound_pan(static_cast<unsigned>(rain), 20), "source live SFX pan failed");
            require(session.sound_volume(static_cast<unsigned>(rain), 0x4800), "source live SFX volume failed");
            require(session.sound_priority(static_cast<unsigned>(rain), 120), "source live SFX priority failed");
        }
        if (tick == 120) {
            require(session.stop_bgm(), "intro BGM stop failed");
            require(session.stop_sound(static_cast<unsigned>(rain)), "intro SFX stop failed");
            require(session.bgm_volume(0, 0x7f00), "menu player0 volume failed");
            require(session.bgm_volume(1, 0x7f00), "menu player1 volume failed");
            require(session.play_song(0, 0x17), "actual menu song17 request failed");
            int click = -1;
            require(session.play_sound(0x42, {}, click), "actual menu SFX42 request failed");
            require(click >= 0, "actual menu SFX42 has no slot");
        }
        if (controls && tick == 150) {
            std::uint32_t tempo = 0;
            require(session.get_bgm_tempo(0, tempo), "actual menu processed tempo query failed");
            require(tempo != 0, "actual menu sequence never bound");
            require(session.bgm_tempo(0, tempo + tempo / 4), "actual menu tempo edit failed");
            require(session.bgm_reverb(0, 50), "actual menu reverb edit failed");
            require(session.bgm_channel_volume(0, 0, 70), "actual menu channel volume edit failed");
        }
        if (controls && tick == 170) {
            require(session.restart(effects), "actual GAME effects/player recreation request failed");
            require(!session.initialization_ready(), "pending recreation fabricated initialization ready");
            reset_requested = true;
        }
        if (stop_tick != 0 && tick == stop_tick) { require(session.stop(), "source audio stop failed"); requested_stop = true; }
        a::TaskView built;
        require(session.build(built), "source GAME audio service build failed");
        if (built.token.serial != 0) execute(built);
        if (reset_requested && !reset_complete && session.initialization_ready()) {
            require(session.service().rdram_words().data() == stable, "actual effects recreation replaced RSP-borrowed allocation");
            require(session.bgm_volume(0, 0x7f00), "recreated real player volume failed");
            require(session.play_song(0, 0x17), "recreated actual menu sequence failed");
            int sound = -1;
            require(session.play_sound(0x43, {0x6000, 110, 30, 0.75f}, sound), "recreated actual SFX player failed");
            require(sound >= 0, "recreated actual SFX player has no owned slot");
            reset_complete = true;
            stop_tick = tick + 60;
        }
        if (session.state() == g::Session::State::draining) {
            require(requested_stop && session.service().voices_retired(), "drain began before actual source clients/physical/task/PCM owners retired");
            require(session.poll_drain(), "first checked capture drain poll failed");
            require(session.state() == g::Session::State::draining, "pending checked consumer was fabricated complete");
            require(session.poll_drain(), "second checked capture drain poll failed");
            break;
        }
    }
    require(session.state() == g::Session::State::drained && capture.finishes == 1, "bounded actual audio stop did not cleanly retire and drain");
    require(reset_complete, "bounded actual effects/client recreation never retired its preceding graph");
    require(session.service().voices_retired() && !session.service().has_lease() && session.service().rdram_words().data() == stable,
        "actual audio graph leaked an owner or replaced borrowed stable RDRAM");
    require(session.accepted_frames() * 2 == capture.used, "checked output acceptance differs from retained PCM frame count");
    capture.samples.resize(capture.used); result.samples = std::move(capture.samples);
    return result;
}
std::size_t differences(const Run& first, const Run& second) {
    require(first.quotas == second.quotas && first.samples.size() == second.samples.size(), "controlled audio comparisons changed source quota/time domain");
    std::size_t count = 0;
    for (std::size_t i = 0; i < first.samples.size(); ++i) count += first.samples[i] != second.samples[i];
    return count;
}
std::size_t differences_before_stop(const Run& first, const Run& second) {
    constexpr std::size_t tasks = 160; // Before intentional real graph recreation.
    require(first.quotas.size() >= tasks && second.quotas.size() >= tasks &&
        std::equal(first.quotas.begin(), first.quotas.begin() + tasks, second.quotas.begin()),
        "live control comparisons changed pre-stop source quota/time domain");
    std::size_t samples = 0;
    for (std::size_t i = 0; i < tasks; ++i) samples += first.quotas[i] * 2u;
    require(first.samples.size() >= samples && second.samples.size() >= samples, "checked capture lost pre-stop PCM");
    std::size_t count = 0;
    for (std::size_t i = 0; i < samples; ++i) count += first.samples[i] != second.samples[i];
    return count;
}

template<class Range, class Expected>
void require_exact(const Range& actual, const Expected& expected, const char* extent) {
    const auto mismatch = std::ranges::mismatch(actual, expected);
    if (mismatch.in1 != actual.end() || mismatch.in2 != expected.end())
        throw std::runtime_error(std::string(extent) + " first differs at index " +
                                 std::to_string(mismatch.in1 - actual.begin()));
}
std::span<const std::uint32_t> rdram_region(const a::AudioService& service, std::uint32_t address, std::uint32_t bytes) {
    return service.rdram_words().subspan(address / 4u, bytes / 4u);
}
void require_owned_service_task(const a::AudioService& service, const a::TaskView& view,
                                std::uint64_t id, std::uint32_t frames, std::uint32_t rate) {
    using Service = a::AudioService;
    require(view.token.owner != 0 && view.token.serial == id && view.service_id == id &&
            view.frame_count == frames && view.synthesis_rate == rate && service.has_lease(),
            "direct task did not own the expected service, serial or executing lease");
    require(view.command_address == Service::command_address && view.command_bytes != 0 &&
            view.command_bytes % 8 == 0 && view.command_bytes <= Service::command_limit - view.command_address &&
            view.pcm_address == Service::pcm_address, "invalid direct command or PCM extent");
}

// Raw AudioService tasks use the admitted RSP borrower but return PCM directly
// to the service consumer rather than going through the GAME scheduler.
a::PcmView execute_service_task(a::AudioService& service, isle::private_audio::Execution& execution,
                                const a::TaskView& built) {
    require(isle::private_audio::Execution::ready(&execution, service.rdram_words()),
            "direct audio task lost its RSP borrower");
    std::int16_t left, right;
    const a::PcmView before_terminal{built.token, built.pcm_address, built.frame_count, built.synthesis_rate};
    require(service.read_pcm(before_terminal, 0, left, right) == a::Error::stale_task,
            "executing task exposed PCM before the actual terminal");
    const isle::rsp::Task rsp_task{2, 0, 0x107000, 0x100, 0x3d980, 0x1000, 0x44ba0, 0x800,
        0, 0, 0, 0, built.command_address, built.command_bytes, 0, 0};
    a::PcmView pcm;
    isle::rsp::Result terminal;
    try {
        terminal = execution.machine->execute(rsp_task, execution.snapshot.canonical().subspan(0xb70, 0x100), {10000000, 0});
    } catch (...) {
        service.complete(built.token, false, pcm);
        throw;
    }
    const bool success = bool(terminal) && terminal.sp_status == 0x203 && terminal.packets == 0 &&
        terminal.packet_words == 0 && terminal.full_syncs == 0 && terminal.dma_reads != 0 && terminal.dma_writes != 0;
    const auto completed = service.complete(built.token, success, pcm);
    require(success && completed == a::Error::none, "direct audio task did not reach its checked RSP terminal");
    require(pcm.token == built.token && pcm.address == built.pcm_address &&
            pcm.frame_count == built.frame_count && pcm.synthesis_rate == built.synthesis_rate && service.has_lease(),
            "actual terminal did not transfer the task to its PCM owner");
    return pcm;
}

int service_rollback(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    namespace s = a::sfx;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr unsigned voices = 2, rejected_frames = 1024, frames = 16, rate = 32006;
    constexpr std::uint32_t history_bytes = 32, resample_offset = 0x40;

    // The same authored one-sample infinite loop as command_failure_rolls_back_clients.
    f::Fixture fixture;
    f::put32(*fixture.bank, 128, 1);
    (*fixture.table)[1] = std::byte{0x77};
    const auto bank = fixture.decode();
    require(bool(bank), "authored rollback bank did not hydrate");
    const std::array banks{bank.asset};
    const auto coefficients = f::coefficients();
    const auto make = [&] { return Service::create(banks, {rate, voices}, coefficients, {a::effects::Routing::direct}); };
    auto recovered = make(), control = make();
    require(bool(recovered) && bool(control), "paired rollback services did not initialize");
    Execution recovered_rsp{snapshot, nullptr, {}}, control_rsp{snapshot, nullptr, {}};
    require(Execution::initialize(&recovered_rsp, recovered.service->rdram_words()) &&
            Execution::initialize(&control_rsp, control.service->rdram_words()),
            "paired rollback RSP borrowers did not initialize");

    struct FirstTask {
        a::TaskView view;
        std::array<std::uint16_t, voices> slots;
    };
    const auto first_task = [&](Service& service, bool reject_first) {
        s::Config config;
        config.max_sounds = voices;
        config.first_due = a::RawSampleTime{0};
        a::PlayerId id;
        require(service.add_sound_player(config, id), "rollback SoundPlayer registration failed");
        auto player = service.player(id);
        a::SoundId sound;
        require(service.sound_id(f::selected(bank.asset), sound), "rollback authored sound unavailable");
        s::Parameters parameters;
        parameters.pitch = 65535.0f / 32768.0f;
        std::array<s::SoundHandle, voices> handles;
        for (auto& handle : handles)
            require(player.stage_start(sound, parameters, handle), "short-loop start staging failed");
        require(player.stage(), "short-loop starts did not publish");

        if (reject_first) {
            a::TaskView failed;
            require(service.build({1, 0, rejected_frames}, failed) == a::Error::command_capacity &&
                    failed.token == a::TaskToken{} && failed.command_bytes == 0 && !service.has_lease(),
                    "1024-frame short-loop overflow published work for a terminal");
            require(service.synth().control_frontier().value == 0, "failed build moved the control frontier");
            for (const auto handle : handles) {
                s::Status status;
                require(player.status(handle, status) == a::Error::none && !status.bound,
                        "failed build did not preserve an unbound playback");
            }
        }

        // Identical controls in both legs; only recovery attempted the failed build.
        for (const auto handle : handles)
            require(player.stage_pitch(handle, 1.0f), "retry pitch staging failed");
        require(player.stage(), "retry pitches did not publish");
        FirstTask built;
        require(service.build({1, 0, frames}, built.view), "first 16-frame rollback task did not build");
        const auto& view = built.view;
        require_owned_service_task(service, view, 1, frames, rate);
        for (std::size_t i = 0; i < handles.size(); ++i) {
            s::Status status;
            a::BindingInfo binding;
            require(player.status(handles[i], status) == a::Error::none && status.active && status.bound &&
                    service.synth().binding(status.voice, binding) == a::Error::none &&
                    binding.bound && binding.physical_slot < voices, "first 16-frame task lost a physical binding");
            built.slots[i] = binding.physical_slot;
        }
        require(built.slots[0] != built.slots[1], "short-loop playbacks did not bind distinct voices");
        return built;
    };
    const auto retry = first_task(*recovered.service, true);
    const auto clean = first_task(*control.service, false);
    require(retry.view.token.owner != clean.view.token.owner, "paired services shared a task owner");
    require(retry.slots == clean.slots, "rollback changed the playbacks' physical bindings");

    const auto acmd = rdram_region(*recovered.service, retry.view.command_address, retry.view.command_bytes);
    require_exact(acmd, rdram_region(*control.service, clean.view.command_address, clean.view.command_bytes), "Acmd word");
    for (const auto slot : retry.slots) {
        const auto state = Service::state_address + slot * Service::state_stride;
        bool looped = false;
        for (std::size_t i = 0; i < acmd.size(); i += 2) {
            if (acmd[i] != 0x01020000u || acmd[i + 1] != state) continue;
            require(i >= 2 && acmd[i - 2] == 0x0f000000u, "loop ADPCM command lost its immediately preceding SETLOOP");
            looped = true;
        }
        require(looped, "first actual task did not loop both physical voices");
    }

    const auto recovered_view = execute_service_task(*recovered.service, recovered_rsp, retry.view);
    const auto control_view = execute_service_task(*control.service, control_rsp, clean.view);
    std::array<std::int16_t, frames * 2> recovered_pcm, control_pcm;
    require(recovered.service->copy_pcm(recovered_view, recovered_pcm), "recovered terminal PCM copy failed");
    require(control.service->copy_pcm(control_view, control_pcm), "control terminal PCM copy failed");
    require_exact(recovered_pcm, control_pcm, "PCM sample");
    for (const auto slot : retry.slots) {
        const auto base = Service::state_address + slot * Service::state_stride;
        require_exact(rdram_region(*recovered.service, base, history_bytes), rdram_region(*control.service, base, history_bytes),
                      "ADPCM32 history word");
        require_exact(rdram_region(*recovered.service, base + resample_offset, history_bytes),
                      rdram_region(*control.service, base + resample_offset, history_bytes), "RS32 state word");
    }

    require(recovered.service->release(recovered_view.token), "recovered terminal PCM release failed");
    require(control.service->release(control_view.token), "control terminal PCM release failed");
    require(!recovered.service->has_lease() && !control.service->has_lease(), "paired PCM releases left a live lease");

    std::cout << "actual_service_rollback=passed rejected_frames=" << rejected_frames
        << " rejected_terminals=0 first_frames=" << frames << " bound_voices=" << voices
        << " acmd_bytes=" << retry.view.command_bytes << " pcm_bytes=" << std::span(recovered_pcm).size_bytes()
        << " adpcm_bytes=" << voices * history_bytes << " rs_bytes=" << voices * history_bytes
        << " actual_terminals=2 pcm_releases=2 original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

int csp_rollback(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    namespace csp = a::csp;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr unsigned frames = 16, malformed_due = 32, rejected_frames = 64, rate = 32006, voices = 2;
    constexpr std::uint32_t adpcm_bytes = 32, resample_offset = 0x40;
    constexpr std::size_t recovered = 0, cold = 1;

    f::Fixture fixture;
    // Two distinct audible ADPCM blocks, so the second task must advance history.
    for (std::size_t block = 0; block < 2; ++block) {
        const auto start = fixture.table->data() + block * 9;
        *start = std::byte{0x90};
        std::fill_n(start + 1, 8, block == 0 ? std::byte{0x77} : std::byte{0x99});
    }
    const auto bank = fixture.decode();
    require(bool(bank), "authored CSP rollback bank did not hydrate");
    const auto [good_song, bad_song] = f::csp_rollback_sequences();
    const std::array banks{bank.asset};
    const auto coefficients = f::coefficients();
    const auto make = [&] { return Service::create(banks, {rate, voices}, coefficients, {a::effects::Routing::direct}); };
    auto recovered_service = make(), cold_service = make();
    require(bool(recovered_service) && bool(cold_service), "paired CSP rollback services did not initialize");
    const std::array services{recovered_service.service.get(), cold_service.service.get()};
    std::array<Execution, 2> rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};

    const auto register_players = [&](Service& service) {
        a::PlayerId good_id, bad_id;
        require(service.add_sequence_player({bank.asset, 0, good_song}, good_id), "good CSP registration failed");
        require(service.add_sequence_player({.bank = bank.asset, .sequences = bad_song,
                    .first_due = a::RawSampleTime{malformed_due}}, bad_id), "malformed CSP registration failed");
        std::array players{service.sequence_player(good_id), service.sequence_player(bad_id)};
        for (auto& player : players) {
            require(player.stage_sequence(0), "CSP bind staging failed");
            require(player.stage_play(), "CSP play staging failed");
            require(player.stage(), "CSP controls did not publish");
        }
        return players;
    };
    const std::array players{register_players(*services[recovered]), register_players(*services[cold])};
    for (std::size_t arm = 0; arm < services.size(); ++arm)
        require(Execution::initialize(&rsp[arm], services[arm]->rdram_words()), "paired CSP RSP borrower initialization failed");

    const auto unbound = [](const csp::Status& status) {
        return status.playback == csp::Playback::stopped && !status.bound && status.active_notes == 0 &&
               status.bound_notes == 0 && status.scheduled_events == 0;
    };
    const auto check_state = [&](std::size_t arm, unsigned frontier) {
        csp::Status good, bad;
        csp::ChannelStatus channel;
        require(services[arm]->synth().control_frontier().value == frontier, "CSP rollback moved the frontier");
        require(players[arm][0].status(good), "good CSP status unavailable");
        require(players[arm][0].channel_status(0, channel), "good CSP channel status unavailable");
        require(players[arm][1].status(bad), "malformed CSP status unavailable");
        require(unbound(bad), "malformed callback escaped rollback or ran at the frame-32 endpoint");
        if (frontier == 0) {
            require(unbound(good) && channel.gain_scale == 120 && channel.priority == 0 && services[arm]->voices_retired(),
                    "rejected CSP task leaked controls, calendar state or physical voice ownership");
        } else {
            require(good.playback == csp::Playback::playing && good.bound && !good.ended &&
                    good.active_notes == 1 && good.bound_notes == 1 && good.scheduled_events == 1 &&
                    channel.gain_scale == 64 && channel.priority == 99,
                    "CC21 then CC16 did not reach the single bound good note and its pending duration-off");
        }
    };
    // Both long builds let the good CSP render before the bad CSP's Note On
    // and malformed lookahead. Only the recovered arm attempts this window.
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        a::TaskView rejected;
        require(services[recovered]->build({1, 0, rejected_frames}, rejected) == a::Error::invalid_resource &&
                rejected.token == a::TaskToken{} && rejected.command_bytes == 0 && !services[recovered]->has_lease(),
                "malformed CSP build did not reject without publishing work for a terminal");
        check_state(recovered, 0);
    }

    std::array<a::TaskView, 2> tasks;
    std::array<std::uint64_t, 2> owners{};
    std::uint32_t state_address = 0, first_adpcm_word = 0, total_acmd_bytes = 0;
    unsigned terminals = 0, releases = 0;
    for (std::uint64_t id = 1; id <= 2; ++id) {
        const bool first = id == 1;
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            auto& task = tasks[arm];
            require(service.build({id, 0, frames}, task), "consecutive CSP rollback task did not build");
            require_owned_service_task(service, task, id, frames, rate);
            if (first) owners[arm] = task.token.owner;
            require(task.token.owner == owners[arm], "CSP continuation changed the task owner");
            check_state(arm, static_cast<unsigned>(id) * frames);
        }
        require(owners[recovered] != owners[cold], "paired CSP services shared a task owner");

        const auto acmd = rdram_region(*services[recovered], tasks[recovered].command_address, tasks[recovered].command_bytes);
        require_exact(acmd, rdram_region(*services[cold], tasks[cold].command_address, tasks[cold].command_bytes), "CSP Acmd word");
        total_acmd_bytes += tasks[recovered].command_bytes;
        unsigned resamples = 0;
        for (std::size_t i = 0; i < acmd.size(); i += 2) {
            if (acmd[i] >> 24 != 0x05) continue;
            const auto address = acmd[i + 1];
            const auto base = Service::state_address + resample_offset;
            require((acmd[i] & 0x00ff0000u) == (first ? 0x00010000u : 0u) &&
                    address >= base && address < base + voices * Service::state_stride &&
                    (address - base) % Service::state_stride == 0,
                    "CSP task did not initialize then continue a physical voice resampler");
            if (first) state_address = address - resample_offset;
            require(address == state_address + resample_offset, "CSP continuation changed the physical history slot");
            ++resamples;
        }
        require(resamples == 1, "CSP task did not render exactly one good voice");

        std::array<a::PcmView, 2> views;
        std::array<std::array<std::int16_t, frames * 2>, 2> pcm;
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            views[arm] = execute_service_task(service, rsp[arm], tasks[arm]);
            ++terminals;
            require(service.copy_pcm(views[arm], pcm[arm]), "owned CSP terminal PCM copy failed");
        }
        require_exact(pcm[recovered], pcm[cold], "CSP PCM sample");
        require(std::ranges::any_of(pcm[recovered], [](auto sample) { return sample != 0; }), "good CSP PCM was silent");
        const auto adpcm = rdram_region(*services[recovered], state_address, adpcm_bytes);
        require_exact(adpcm, rdram_region(*services[cold], state_address, adpcm_bytes), "CSP ADPCM32 history word");
        if (first) {
            first_adpcm_word = adpcm.front();
            require(first_adpcm_word != 0, "first CSP task did not write audible ADPCM history");
        } else {
            require(adpcm.front() != first_adpcm_word, "CSP continuation did not advance ADPCM history");
        }
        const auto rs = rdram_region(*services[recovered], state_address + resample_offset, 12);
        const auto cold_rs = rdram_region(*services[cold], state_address + resample_offset, 12);
        // Four history samples and one BE16 phase; exclude the unused halfword.
        require_exact(rs.first(2), cold_rs.first(2), "CSP resampler history word");
        require((rs[2] >> 16) == (cold_rs[2] >> 16), "CSP resampler phase differs");

        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            require(services[arm]->release(views[arm].token), "owned CSP terminal PCM release failed");
            require(!services[arm]->has_lease(), "CSP terminal PCM release left a live lease");
            ++releases;
        }
    }
    std::cout << "actual_csp_rollback=passed rejected_builds=2 rejected_terminals=0"
        << " frames_per_task=" << frames << " tasks_per_arm=2 malformed_deferred_at=" << malformed_due
        << " acmd_bytes_per_arm=" << total_acmd_bytes << " pcm_bytes_per_arm=" << 2 * frames * 4
        << " exact_voice_state=ADPCM32+RS10 actual_terminals=" << terminals
        << " pcm_releases=" << releases << " original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#include "audio_rsp_finite_adpcm.hpp"
#include "audio_rsp_wet_bus.hpp"
#include "audio_rsp_displacement.hpp"
#include "audio_rsp_deferred_free.hpp"
#include "audio_rsp_finite_sfx.hpp"
#include "audio_rsp_sticky_controls.hpp"
#include "audio_rsp_tied_deadline.hpp"
#include "audio_rsp_ordinary_restart.hpp"

constexpr std::uint32_t silent_variant = 0x16;

struct FirstNote {
    a::SequenceEvent event{};
    unsigned program = 0, volume = 127;
};

void require_decoded(const a::SequenceReadResult& result) {
    if (!result)
        throw std::runtime_error("compact sequence decode error=" + std::to_string(static_cast<int>(result.error)) +
            " track=" + std::to_string(result.track) + " offset=" + std::to_string(result.offset));
}

FirstNote first_note(const a::SequenceEntry& entry, std::size_t& tracks) {
    a::SequenceReader reader;
    require_decoded(reader.start(entry));
    // start() has validated the 16 big-endian track offsets. Count present
    // tracks separately from positive Note Ons (EOT can exist without either).
    for (std::size_t i = 0; i < a::SequenceReader::track_count; ++i) {
        const auto offset = entry.encoded.subspan(i * 4, 4);
        tracks += std::any_of(offset.begin(), offset.end(), [](std::byte byte) { return byte != std::byte{}; });
    }
    require(tracks != 0, "empty authored track set");
    std::array<unsigned, 16> programs{}, volumes;
    volumes.fill(127);
    for (unsigned i = 0; i < 4096; ++i) {
        a::SequenceEvent event;
        a::SequenceReadResult decoded;
        const auto step = reader.next(event, decoded);
        require_decoded(decoded);
        if (step == a::SequenceStep::end || event.kind == a::SequenceEventKind::sequence_end)
            throw std::runtime_error("authored tracks ended without a positive Note On");
        if (event.kind != a::SequenceEventKind::midi) continue;
        const std::size_t channel = event.status & 0x0fu;
        switch (event.status & 0xf0) {
        case 0xc0: programs[channel] = event.data1; break;
        case 0xb0: if (event.data1 == 7) volumes[channel] = event.data2; break;
        case 0x90: if (event.data2 != 0) return {event, programs[channel], volumes[channel]}; break;
        }
    }
    throw std::runtime_error("no positive Note On in bounded authored event prefix");
}

struct SongWindow {
    std::size_t tracks = 0, starts = 0, nonzero = 0;
    std::uint64_t tasks = 0, frames = 0;
    unsigned peak = 0;
    FirstNote note{};
};

void song_window(const isle::rom::Snapshot& snapshot, const g::Resources& resources, a::effects::Config effects,
                 isle::private_audio::Capture& capture, std::uint32_t song, SongWindow& result) {
    constexpr unsigned quiet_ticks = 4, play_ticks = 120, retire_ticks = 60;
    const bool expect_silence = song == silent_variant;
    result.note = first_note(resources.sequences.sequences()[song], result.tracks);
    if (expect_silence) {
        // Pinned US GAME S1 entry 0x16 is not empty: its single track authors
        // this sparse looped note. CC7=10 and velocity=1 quantize its linear
        // gain to zero even at full GAME master volume.
        const auto& note = result.note.event;
        require(result.tracks == 1 && note.track == 0 && note.status == 0x90 && note.tick == 60 &&
                note.data1 == 60 && note.data2 == 1 && note.duration_ticks == 10 &&
                result.note.program == 75 && result.note.volume == 10, "authored silent variant identity changed");
    }

    capture.used = capture.finishes = capture.polls = 0;
    capture.state = g::Output::State::ready;
    isle::private_audio::Execution execution{snapshot, nullptr, {}};
    auto made = g::Session::create(resources, effects, capture.output(), execution.executor());
    require(bool(made), "fresh catalog Session/executor initialization failed");
    auto& session = *made.session;
    const auto* stable = session.service().rdram_words().data();
    require(session.has_song(song), "catalog song rejected by GAME");
    require(!session.bgm_playing(0) && !session.bgm_playing(1) && session.service().voices_retired(),
            "fresh graph was not quiet");
    const auto build = [&] {
        a::TaskView task;
        const auto error = session.build(task);
        if (error != a::Error::none) {
            if (task.token.serial != 0) session.complete(task.token, false);
            throw std::runtime_error("GAME task build error=" + std::to_string(static_cast<int>(error)));
        }
        if (task.token.serial == 0) return;
        require(task.token.serial == result.tasks + 1 && task.service_id == session.source_frame_epoch() &&
                task.synthesis_rate == g::source_rate && task.frame_count != 0 &&
                task.frame_count <= a::AudioService::max_frames, "invalid task/frame accounting");
        require(task.command_address == a::AudioService::command_address && task.command_bytes != 0 &&
                task.command_bytes % 8 == 0 &&
                task.command_bytes <= a::AudioService::command_limit - task.command_address,
                "invalid command extent");
        const auto words = session.service().rdram_words();
        for (auto at = task.command_address / 4; at < (task.command_address + task.command_bytes) / 4; at += 2) {
            const auto op = words[at] & 0xffff0000u;
            const auto state = words[at + 1];
            // A_INIT RESAMPLE to a physical voice's history, not an FX DMA or
            // just a requested/bound song. SFX and the other CSP stay idle.
            if (op == 0x05010000u && state >= a::AudioService::state_address &&
                state < a::AudioService::state_address + a::AudioService::max_physical_voices * a::AudioService::state_stride &&
                (state - a::AudioService::state_address) % a::AudioService::state_stride == 0x40)
                ++result.starts;
        }
        const auto actual = isle::private_audio::execute(session, execution, task);
        require(actual.dma_reads != 0 && actual.dma_writes != 0 && session.service().has_lease(),
                "real RSP task did not retain a completed DMA/PCM owner");
        ++result.tasks;
        result.frames += task.frame_count;
    };
    std::uint64_t tick = 0;
    const auto pump = [&] {
        ++tick;
        require(session.retrace(tick, tick * 1000000000ull / 60), "catalog source retrace failed");
        require(session.submit(), "catalog checked capture rejected PCM");
        build();
    };
    build();
    for (unsigned i = 0; i < quiet_ticks; ++i) pump();
    const auto written = [&] { return std::span<const std::int16_t>(capture.samples).first(capture.used); };
    require(capture.used != 0 && result.starts == 0 &&
            std::all_of(written().begin(), written().end(), [](auto value) { return value == 0; }),
            "quiet preroll produced a physical note or nonzero PCM");
    const auto quiet_samples = capture.used;
    require(session.bgm_volume(0, 0x7f00), "catalog main CSP volume failed");
    require(session.play_song(0, song), "catalog GAME song request failed");
    for (unsigned i = 0; i < play_ticks; ++i) pump();
    const auto playback = written().subspan(quiet_samples);
    require(!playback.empty(), "catalog playback window had no accepted PCM");
    // Only this cue was requested on the fresh graph, and its captured preroll was all zero.
    result.nonzero = static_cast<std::size_t>(std::count_if(playback.begin(), playback.end(), [](auto value) { return value != 0; }));
    const auto play_starts = result.starts;
    std::uint32_t tempo = 0;
    require(session.get_bgm_tempo(0, tempo), "catalog main CSP tempo query failed");
    require(!session.bgm_playing(1), "unexpected auxiliary CSP activity");

    require(session.stop(), "catalog GAME stop failed");
    for (unsigned i = 0; i < retire_ticks && session.state() == g::Session::State::stopping; ++i) pump();
    require(session.state() == g::Session::State::draining && session.service().voices_retired() &&
            !session.service().has_lease() && !session.bgm_playing(0) && !session.bgm_playing(1),
            "catalog stop did not retire song/voice/task/PCM owners within its bound");
    require(session.poll_drain(), "catalog first checked drain poll failed");
    require(session.state() == g::Session::State::draining, "catalog drain completed before consumer acknowledgment");
    require(session.poll_drain(), "catalog second checked drain poll failed");
    require(session.state() == g::Session::State::drained && capture.state == g::Output::State::drained &&
            capture.finishes == 1 && capture.polls == 2 && session.accepted_frames() == result.frames &&
            capture.used == result.frames * 2 && session.source_frame_epoch() == result.tasks &&
            session.service().rdram_words().data() == stable && execution.borrowed == stable,
            "catalog drain/capture/frame or stable-owner accounting differs");
    made.session.reset();
    require(execution.borrowed == nullptr && !execution.machine, "catalog Session did not release its RSP borrower");

    require(tempo != 0, "authored note exists but GAME never bound the song");
    require(play_starts != 0, "authored note exists but no physical note was scheduled in the playback window");
    if (expect_silence) {
        for (const auto value : written().subspan(quiet_samples))
            result.peak = std::max(result.peak, static_cast<unsigned>(std::abs(static_cast<int>(value))));
        // Allow one LSB of envelope/FX rounding residue in the captured output.
        require(result.peak <= 1, "authored silent variant produced audible output");
    } else {
        require(result.nonzero != 0, "scheduled notes made no nonzero PCM contribution in the playback window");
    }
}

int all_songs(const isle::rom::Snapshot& snapshot, const g::Resources& resources) {
    const auto count = resources.sequences.sequences().size();
    require(count == 37, "pinned US GAME song catalog did not admit all 37 entries");
    std::array<a::effects::Section, 8> sections;
    a::effects::Config effects;
    require(g::native_startup_effects(resources, sections, effects), "native GAME default effects configuration failed");
    isle::private_audio::Capture capture;
    unsigned attempted = 0, active = 0, silent = 0;
    std::uint64_t tasks = 0, frames = 0;
    for (std::uint32_t song = 0; song < count; ++song) {
        ++attempted;
        SongWindow result;
        try {
            song_window(snapshot, resources, effects, capture, song, result);
            if (song == silent_variant) ++silent;
            else ++active;
        } catch (const std::exception& failure) {
            std::cerr << "game-audio-rsp-smoke: song=0x" << std::hex << song << std::dec << " " << failure.what()
                << " authored_tracks=" << result.tracks << " tasks=" << result.tasks
                << " physical_starts=" << result.starts << " nonzero_samples=" << result.nonzero;
            const auto& note = result.note.event;
            if (note.data2 != 0)
                std::cerr << " first_note_tick=" << note.tick << " track=" << unsigned(note.track)
                    << " channel=" << (note.status & 15) << " program=" << result.note.program
                    << " key=" << unsigned(note.data1) << " velocity=" << unsigned(note.data2);
            if (song == silent_variant) std::cerr << " peak=" << result.peak;
            std::cerr << '\n';
        }
        tasks += result.tasks;
        frames += result.frames;
    }
    const bool passed = silent == 1 && active + silent == attempted;
    std::cout << "actual_all_songs_audio=" << (passed ? "passed" : "failed")
        << " attempted=" << attempted << " active=" << active << " authored_silent=" << silent
        << " authored_silent_song=0x" << std::hex << silent_variant << std::dec
        << " anomalies=" << attempted - active - silent << " tasks=" << tasks << " frames=" << frames
        << " capture=checked_owned parity=not_claimed\n";
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}

constexpr unsigned native_vi_bound = 240, contrast_vi_bound = 16, hold_vis = 3;
constexpr std::uint64_t native_vi_ns = 16666667;
constexpr std::uint32_t stall_prefix = 7;

struct NativeCapture {
    isle::private_audio::Capture owned;
    std::span<const std::int16_t> pcm;
    std::uint32_t offset = 0, limit = 0;
    unsigned offers = 0;

    static g::Output::Acceptance submit(void* p, std::span<const std::int16_t> block) noexcept {
        auto& c = *static_cast<NativeCapture*>(p);
        ++c.offers;
        const auto suffix = c.pcm.subspan(c.offset * 2u);
        if (c.owned.state != g::Output::State::ready || block.empty() ||
            !std::equal(block.begin(), block.end(), suffix.begin(), suffix.end())) return {};
        const auto frames = std::min(c.limit, static_cast<std::uint32_t>(block.size() / 2u));
        if (frames == 0) return {g::Output::Submit::would_block, 0};
        const auto accepted = isle::private_audio::Capture::submit(&c.owned, block.first(frames * 2u));
        if (accepted.result != g::Output::Submit::accepted) return accepted;
        c.offset += accepted.accepted_frames;
        return {frames * 2u == block.size() ? g::Output::Submit::accepted : g::Output::Submit::would_block,
                accepted.accepted_frames};
    }
    g::Output output() noexcept {
        using Capture = isle::private_audio::Capture;
        return {this, [](void* p) noexcept { return Capture::inspect(&static_cast<NativeCapture*>(p)->owned); },
            submit, [](void* p) noexcept { return Capture::finish(&static_cast<NativeCapture*>(p)->owned); },
            [](void* p) noexcept { return Capture::poll(&static_cast<NativeCapture*>(p)->owned); }};
    }
};

class NativeStallRun {
public:
    NativeStallRun(const char* label, const isle::rom::Snapshot& snapshot, const g::Resources& resources,
                   a::effects::Config effects)
        : label_(label), execution_{snapshot, nullptr, {}},
          made_(g::Session::create(resources, effects, capture_.output(), execution_.executor())) {
        require(bool(made_), "Native stall Session/executor initialization failed");
        ram_ = service().rdram_words().data();
        machine_ = execution_.machine.get();
        check_owner();
        require(service().voices_retired(), "Native stall case did not begin with fresh clients");
    }

    g::Session& session() { return *made_.session; }
    a::AudioService& service() { return session().service(); }

    void title() {
        require(session().bgm_volume(0, 0x7f00), "Native title volume request failed");
        require(session().play_song(0, 0x19), "Native title cue request failed");
        event("title") << " cue=0x19 volume=0x7f00\n";
    }
    void lower_volume(const char* boundary) {
        require(session().bgm_volume(0, 0x1000), "Native contrast volume request failed");
        event(boundary) << " volume=0x1000 serial=" << task_.token.serial << '\n';
    }
    void notify() {
        require(vi < native_vi_bound, "Native stall case exceeded 240 fixed VIs");
        const auto ns = vi * native_vi_ns;
        const auto epoch = session().source_frame_epoch();
        require(session().retrace(++vi, ns), "Native fixed-ordinal notification failed");
        require(session().source_frame_epoch() == epoch, "Native notification advanced the build epoch");
        sampled_ = session().native_ai_frames();
        // Local VI1 services the already-published pre-clock bootstrap. Other
        // notifications can coalesce: only the latest one consumed by a build
        // can contribute its sample to the following build.
        if (vi == 1) { lagged_ = sampled_; lag_vi_ = vi; }
        event("vi") << " ns=" << ns << " sampled_head=" << sampled_
            << " lease=" << service().has_lease() << " accepted=" << session().accepted_frames() << '\n';
    }
    bool build() {
        const auto epoch = session().source_frame_epoch();
        const auto head = session().native_ai_frames();
        const bool ready = session().initialization_ready();
        const bool retired = service().voices_retired();
        const bool pending_fx = !ready && retired && has_fx_state();
        const auto resets = execution_.resets;
        a::TaskView next;
        const auto error = session().build(next);
        if (error != a::Error::none && next.token.serial) session().complete(next.token, false);
        require(error, "Native service build failed");
        check_owner();
        const bool reset = !ready && session().initialization_ready();
        require(execution_.resets == resets + (reset && next.token.serial != 0),
                "Native live RSP reset did not coincide exactly once with fresh graph publication");
        if (!next.token.serial) {
            require(!reset && session().source_frame_epoch() == epoch &&
                    service().has_lease() == (task_.token.serial != 0), "Native no-work build changed readiness, epoch or lease");
            return false;
        }
        // Recreation seeds the first fresh build with the current AI head.
        // Normal builds use the sample carried from the previous serviced VI,
        // *not* the VI sample or the post-submit head seen at this build.
        const auto eligible = reset ? head : lagged_;
        const auto expected = quota(eligible);
        require(!task_.token.serial && (built_ == 0 || vi > last_build_vi_) &&
                next.token.owner != 0 && (built_ == 0 || next.token.owner == task_owner) &&
                next.token.serial == built_ + 1 && next.service_id == epoch + 1 &&
                next.service_id == session().source_frame_epoch() && next.frame_count == expected &&
                next.synthesis_rate == g::source_rate && service().has_lease(),
                "Native build violated VI, owner, serial or independently reconstructed quota");
        require(next.command_address == a::AudioService::command_address && next.command_bytes != 0 &&
                next.command_bytes % 8 == 0 &&
                next.command_bytes <= a::AudioService::command_limit - next.command_address &&
                next.pcm_address == a::AudioService::pcm_address, "Native task extent was not admitted");
        if (reset) {
            require(retired && !has_fx_state(),
                    "Native reset acknowledged before old physical owners retired or left FX inputs in RAM");
            require(session().native_ai_frames() == head, "Native reset dropped already credited AI frames");
            for (unsigned player = 0; player != 2; ++player) {
                std::uint32_t tempo = 1;
                require(!session().bgm_playing(player) &&
                        session().get_bgm_tempo(player, tempo) == a::Error::none && tempo == 0,
                        "Native reset retained a bound cue instead of registering fresh clients");
            }
            event("reset-fx") << " old_state_nonzero=" << pending_fx << " fresh_state_nonzero=0\n";
            event("reset-rsp") << " same_machine=1 same_ram=1\n";
        }
        event(reset ? "reset-build" : "build") << " owner=" << next.token.owner << " serial=" << next.token.serial
            << " service=" << next.service_id << " head=" << head << " vi_sample=" << sampled_
            << " quota_head=" << eligible << " quota_sample_vi=" << (reset ? vi : lag_vi_)
            << " quota_basis=" << (reset ? "reset-current-head" : "previous-serviced-vi")
            << " frames=" << next.frame_count << " acmd_bytes=" << next.command_bytes
            << " old_clients_retired=" << retired << '\n';
        lag_witness_ |= !reset && expected != quota(sampled_);
        lagged_ = sampled_;
        lag_vi_ = last_build_vi_ = vi;
        task_ = next;
        task_owner = next.token.owner;
        ++built_;
        built_frames_ += next.frame_count;
        return true;
    }
    void idle() { require(!build(), "Native retry built a new task without releasing the existing owner"); }

    const a::TaskView& task() const { return task_; }
    std::span<const std::uint32_t> acmd() {
        return service().rdram_words().subspan(task_.command_address / 4u, task_.command_bytes / 4u);
    }
    bool mixes_voice(bool initializing = false) {
        const auto commands = acmd();
        for (std::size_t word = 0; word < commands.size(); word += 2) {
            const auto op = commands[word];
            // A_ENVMIXER feeds dry/AUX before the shared effect network.
            if ((op >> 24) == 3 && (!initializing || (op & 0x00010000u) != 0)) return true;
        }
        return false;
    }
    void execute() {
        require(task_.token.serial == terminals_ + 1 && capture_.pcm.empty() && service().has_lease(),
                "Native execute did not own exactly the next active task");
        const auto epoch = session().source_frame_epoch();
        const auto actual = isle::private_audio::execute(session(), execution_, task_);
        require(bool(actual) && actual.sp_status == 0x203 && actual.packets == 0 && actual.packet_words == 0 &&
                actual.full_syncs == 0 && actual.dma_reads != 0 && actual.dma_writes != 0 &&
                session().source_frame_epoch() == epoch && service().has_lease(),
                "Native task lacked its actual SP203/no-DPC/DMA terminal or PCM lease");
        const auto samples = std::span(pcm_).first(task_.frame_count * 2u);
        require(service().copy_pcm(pcm_view(), samples), "Native terminal PCM could not be read from its owned RDRAM");
        capture_.pcm = samples;
        capture_start_ = capture_.owned.used;
        ++terminals_;
        event("terminal") << " owner=" << task_.token.owner << " serial=" << task_.token.serial
            << " rsp_error=" << static_cast<int>(actual.error) << " sp=0x" << std::hex << actual.sp_status
            << std::dec << " dpc_packets=" << actual.packets << " dpc_words=" << actual.packet_words
            << " full_syncs=" << actual.full_syncs << " dma_reads=" << actual.dma_reads
            << " dma_writes=" << actual.dma_writes << " imem_writes=" << actual.imem_writes
            << " pcm_bytes=" << samples.size_bytes() << '\n';
    }
    std::span<const std::int16_t> pcm() const { return capture_.pcm; }
    bool signal() const {
        return std::any_of(pcm().begin(), pcm().end(), [](auto sample) { return sample != 0; });
    }
    bool leased() const { return task_.token.serial != 0; }

    std::uint32_t submit(std::uint32_t limit = a::AudioService::max_frames, bool expect_offer = false) {
        const auto epoch = session().source_frame_epoch();
        const auto accepted = session().accepted_frames();
        const auto head = session().native_ai_frames();
        const auto offset = capture_.offset;
        const auto offers = capture_.offers;
        capture_.limit = limit;
        require(session().submit(), "Native checked capture rejected offered PCM or suffix");
        check_owner();
        const auto n = capture_.offset - offset;
        const bool offered = capture_.offers != offers;
        require(capture_.offers == offers + offered && (!expect_offer || offered) &&
                (!offered || !pcm().empty()) && n <= limit &&
                session().accepted_frames() == accepted + n && capture_.owned.used == (accepted + n) * 2u &&
                session().source_frame_epoch() == epoch, "Native retry altered acceptance, epoch or terminal ordering");
        const bool released = !pcm().empty() && capture_.offset == task_.frame_count;
        require(service().has_lease() == (leased() && !released) &&
                (released || session().native_ai_frames() == head), "Native prefix/retry changed AI credit or lease ownership");
        if (offered) event(released ? "release" : "retain") << " serial=" << task_.token.serial
            << " offset=" << offset << " offered=" << task_.frame_count - offset << " accepted=" << n
            << " total=" << session().accepted_frames() << " remaining=" << task_.frame_count - capture_.offset
            << " credited_frames=" << (released ? task_.frame_count : 0)
            << " head=" << session().native_ai_frames() << '\n';
        if (released) {
            const auto written = std::span(capture_.owned.samples).subspan(capture_start_, pcm().size());
            require(std::equal(written.begin(), written.end(), pcm().begin()),
                    "Native capture duplicated, dropped or changed terminal PCM bytes");
            signal_releases += signal();
            require(service().copy_pcm(pcm_view(), pcm_) == a::Error::stale_task,
                    "Native fully accepted PCM token survived release");
            ++released_;
            task_ = {};
            capture_.pcm = {};
            capture_.offset = 0;
        }
        return n;
    }
    void no_write() {
        const auto offers = capture_.offers;
        require(submit() == 0 && capture_.offers == offers, "Native output wrote before a matching terminal or fresh VI");
    }
    void quiet_bootstrap() {
        require(build() && task_.frame_count == 640, "Native pre-clock bootstrap was not 640 frames");
        execute();
        require(!signal(), "Native pre-clock bootstrap published nonzero PCM");
        no_write();
        notify();
        no_write();
        idle();
        require(leased() && session().accepted_frames() == 0 && session().native_ai_frames() == 0,
                "Native bootstrap invented acceptance or AI credit before local VI2");
        notify();
        require(submit() == 640 && session().native_ai_frames() == 640 && !leased(),
                "Native bootstrap did not first transfer and credit its full quota at local VI2");
    }
    void stall_reset_and_drain(const isle::rom::Snapshot& snapshot, const g::Resources& resources,
                               a::effects::Config effects) {
        // Do not select a task from the completed control window. Let the
        // ordinary PCM fence clear and take the next real admitted task.
        while (!build()) { notify(); submit(); }
        execute();
        const auto frames = task_.frame_count;
        const auto epoch = session().source_frame_epoch();
        const auto accepted = session().accepted_frames();
        require(frames > stall_prefix, "Native stall task did not have a suffix");
        no_write();
        do { notify(); } while (submit(stall_prefix) == 0);
        require(capture_.offset == stall_prefix && leased(), "Native stall did not retain exactly a seven-frame prefix");
        std::uint32_t old_tempo = 0;
        require(session().get_bgm_tempo(0, old_tempo) == a::Error::none && old_tempo != 0,
                "Native stall did not retain a bound title client");
        require(session().restart(), "Native restart request with a live suffix failed");
        event("restart") << " serial=" << task_.token.serial << " retained=" << frames - stall_prefix << '\n';
        for (unsigned i = 0; i <= hold_vis; ++i) {
            if (i != 0) notify();
            // Even a second service attempt at the same ordinal cannot
            // alter the coalesced VI, the bytes or the pending reset.
            for (unsigned retry = 0; retry < 2; ++retry) {
                require(submit(0, true) == 0, "Native blocked retry accepted output");
                idle();
                std::uint32_t tempo = 0;
                require(leased() && capture_.offset == stall_prefix && !session().initialization_ready() &&
                        session().source_frame_epoch() == epoch && capture_.owned.finishes == 0 &&
                        session().get_bgm_tempo(0, tempo) == a::Error::none && tempo == old_tempo &&
                        session().accepted_frames() == accepted + stall_prefix,
                        "Native reset or accounting crossed the retained PCM fence");
            }
        }
        require(session().native_ai_frames() == 0, "Native AI did not consume the old buffers over the held VIs");
        require(submit() == frames - stall_prefix && !leased() && session().accepted_frames() == accepted + frames &&
                session().native_ai_frames() == frames && !session().initialization_ready() &&
                !service().voices_retired(), "Native suffix did not release/credit exactly once, before real client retirement");
        no_write();
        const auto before_retirement = built_;
        bool old_voice_mixed = false;
        while (!session().initialization_ready()) {
            if (build()) {
                if (session().initialization_ready()) break;
                old_voice_mixed |= mixes_voice();
                execute();
            }
            notify();
            submit();
        }
        require(built_ > before_retirement + 1 && released_ == built_ - 1 && old_voice_mixed,
                "Native reset omitted actual old-voice retirement tasks or preceded their PCM releases");
        require(leased() && !mixes_voice() && capture_.owned.finishes == 0,
                "Native reset did not publish an unbound task before final stop");
        const auto last_old_pcm = std::span(capture_.owned.samples).subspan(
            capture_start_, capture_.owned.used - capture_start_);
        compare_reset_reference(snapshot, resources, effects, last_old_pcm);
        no_write();
        do { notify(); submit(); } while (leased());
        title();
        bool fresh_voice_started = false, audible_title = false;
        while (!audible_title || leased()) {
            if (build()) {
                fresh_voice_started |= mixes_voice(true);
                const bool mixes_title = mixes_voice();
                execute();
                audible_title = fresh_voice_started && mixes_title && signal();
            }
            notify();
            submit();
        }
        std::uint32_t tempo = 0;
        require(session().bgm_playing(0) && session().get_bgm_tempo(0, tempo) == a::Error::none && tempo != 0,
                "Native fresh title produced no bound cue");
        event("fresh-title") << " physical_start=1 accepted_voice_pcm=1\n";
        require(lag_witness_, "Native case did not witness quota differing from the current VI sample");
        drain();
    }

    void drain() {
        require(session().stop(), "Native final stop request failed");
        event("stop") << " accepted=" << session().accepted_frames() << '\n';
        while (session().state() == g::Session::State::stopping) {
            if (build()) execute();
            if (session().state() == g::Session::State::stopping) { notify(); submit(); }
        }
        require(session().state() == g::Session::State::draining && service().voices_retired() &&
                !session().bgm_playing(0) && !session().bgm_playing(1) && !leased() &&
                built_ == terminals_ && terminals_ == released_ && session().accepted_frames() == built_frames_ &&
                capture_.owned.used == built_frames_ * 2u && capture_.owned.finishes == 1,
                "Native final finish lacked client/task/PCM retirement or frame balance");
        event("finish") << " tasks=" << built_ << " terminals=" << terminals_ << " releases=" << released_
            << " accepted_frames=" << built_frames_ << '\n';
        require(session().poll_drain(), "Native initial checked drain poll failed");
        require(session().state() == g::Session::State::draining, "Native drain skipped the pending consumer acknowledgment");
        event("poll") << " drained=0\n";
        require(session().poll_drain(), "Native final checked drain poll failed");
        require(session().state() == g::Session::State::drained && capture_.owned.state == g::Output::State::drained &&
                capture_.owned.finishes == 1 && capture_.owned.polls == 2, "Native checked drain did not acknowledge completion once");
        event("poll") << " drained=1\n";
        check_owner();
        event("session-retire") << " ram_stable=1 borrower_live=1\n";
        made_.session.reset();
        require(!execution_.machine && execution_.borrowed == nullptr, "Native Session retirement did not release its actual RSP borrower");
        std::cout << "native_stall case=" << label_ << " event=borrower-retired vi=" << vi << '\n';
    }

    unsigned vi = 0, signal_releases = 0;
    std::uint64_t task_owner = 0;

private:
    void compare_reset_reference(const isle::rom::Snapshot& snapshot, const g::Resources& resources,
                                 a::effects::Config effects, std::span<const std::int16_t> last_old_pcm) {
        // One word per stereo frame in the borrowed word-swapped RAM. Only
        // the executing task's output extent is poisoned, never an input
        // range or a PCM lease already available for acceptance.
        constexpr std::int16_t sentinel_left = 0x5a5a, sentinel_right = -0x5a5b;
        const auto poison_pcm = [](a::AudioService& service, const a::TaskView& task) {
            constexpr auto sentinel = (std::uint32_t{sentinel_left} << 16) | static_cast<std::uint16_t>(sentinel_right);
            std::ranges::fill(service.rdram_words().subspan(task.pcm_address / 4u, task.frame_count), sentinel);
        };
        isle::private_audio::Capture capture;
        isle::private_audio::Execution execution{snapshot, nullptr, {}};
        auto clean = g::Session::create(resources, effects, capture.output(), execution.executor());
        require(bool(clean), "Native cold reference could not create a fresh GAME graph and RSP");
        auto& reference = clean.session->service();
        // Match the actual reset quota without guessing a second AI schedule.
        a::TaskView built;
        require(reference.build({1, 0, task_.frame_count}, built), "Native cold reference build failed");
        require(built.frame_count == task_.frame_count && built.synthesis_rate == task_.synthesis_rate &&
                built.command_address == task_.command_address && built.pcm_address == task_.pcm_address,
                "Native cold reference did not match the first reset task geometry");
        const auto actual_commands = acmd();
        const auto reference_commands = reference.rdram_words().subspan(built.command_address / 4u,
                                                                        built.command_bytes / 4u);
        const auto mismatch = std::ranges::mismatch(actual_commands, reference_commands);
        if (mismatch.in1 != actual_commands.end() || mismatch.in2 != reference_commands.end()) {
            event("reset-acmd-difference") << " frames=" << built.frame_count << " actual_bytes=" << actual_commands.size_bytes()
                << " reference_bytes=" << reference_commands.size_bytes()
                << " first_word=" << mismatch.in1 - actual_commands.begin() << '\n';
            throw std::runtime_error("Native reset Acmd differed from the exact unbound reference");
        }

        poison_pcm(reference, built);
        const auto reference_view = execute_service_task(reference, execution, built);
        std::array<std::int16_t, a::AudioService::max_frames * 2> pristine;
        const auto reference_pcm = std::span(pristine).first(built.frame_count * 2u);
        require(reference.copy_pcm(reference_view, reference_pcm), "Native cold reference terminal PCM could not be read");
        require(reference.release(reference_view.token), "Native cold reference PCM release failed");
        poison_pcm(service(), task_);
        execute();
        check_owner();
        const auto actual_pcm = pcm();
        const auto nonzero = [](auto block) { return std::ranges::count_if(block, [](auto sample) { return sample != 0; }); };
        const auto poisoned = [](auto block) {
            return std::ranges::count_if(block, [](auto sample) { return sample == sentinel_left || sample == sentinel_right; });
        };
        const auto actual_poisoned = poisoned(actual_pcm);
        const auto reference_poisoned = poisoned(reference_pcm);
        event("reset-pcm") << " actual_nonzero=" << nonzero(actual_pcm)
            << " reference_nonzero=" << nonzero(reference_pcm) << " ai_head=" << session().native_ai_frames()
            << " actual_sentinel=" << actual_poisoned << " reference_sentinel=" << reference_poisoned << '\n';
        require(actual_poisoned == 0 && reference_poisoned == 0,
                "Native reset RSP did not overwrite its entire PCM destination");
        std::size_t differing = 0, matching_old = 0, first = actual_pcm.size(), last = 0;
        for (std::size_t i = 0; i < actual_pcm.size(); ++i) {
            if (actual_pcm[i] == reference_pcm[i]) continue;
            first = std::min(first, i);
            last = i;
            ++differing;
            matching_old += i < last_old_pcm.size() && actual_pcm[i] == last_old_pcm[i];
        }
        if (differing != 0) {
            event("reset-pcm-difference") << " samples=" << differing << " first_frame=" << first / 2u
                << " last_frame=" << last / 2u << " matching_old_offset=" << matching_old << '\n';
            std::cout << "actual_native_stall_reset=failed reason=reset-terminal-pcm\n";
            throw std::runtime_error("Native reset terminal PCM differed from the exact unbound reference");
        }
    }

    bool has_fx_state() {
        namespace d = a::detail;
        const auto ram = service().rdram_words();
        const auto nonzero = [&](std::uint32_t address, std::uint32_t bytes) {
            return std::ranges::any_of(ram.subspan(address / 4u, bytes / 4u), [](auto word) { return word != 0; });
        };
        if (nonzero(d::effects_ring_address, d::effects_ring_bytes) ||
            nonzero(d::effects_staging_address, d::effects_staging_bytes)) return true;
        for (std::size_t section = 0; section < a::effects::max_sections; ++section)
            if (nonzero(d::effects_history_address(section), d::effects_mutable_section_bytes)) return true;
        return false;
    }
    // 60 Hz source quota: align the nominal and requested length down to
    // 16 frames, with an 80-frame cushion and a one-quantum nominal floor.
    static std::uint32_t quota(std::uint32_t ai_head) {
        constexpr int nominal = (static_cast<int>(g::source_rate) / 60 + 16) & ~15;
        return static_cast<std::uint32_t>(std::max(nominal - 16, nominal + 80 + 16 - static_cast<int>(ai_head))) & ~15u;
    }
    a::PcmView pcm_view() const {
        return {task_.token, task_.pcm_address, task_.frame_count, task_.synthesis_rate};
    }
    void check_owner() {
        require(machine_ && execution_.machine.get() == machine_ && execution_.borrowed == ram_ &&
                service().rdram_words().data() == ram_, "Native task/reset recycled the actual RSP borrower or its RAM");
    }
    std::ostream& event(const char* name) {
        return std::cout << "native_stall case=" << label_ << " event=" << name << " vi=" << vi
            << " epoch=" << session().source_frame_epoch();
    }

    const char* label_;
    NativeCapture capture_;
    isle::private_audio::Execution execution_;
    g::CreateResult made_;
    const std::uint32_t* ram_ = nullptr;
    const isle::rsp::Machine* machine_ = nullptr;
    a::TaskView task_;
    std::array<std::int16_t, a::AudioService::max_frames * 2> pcm_{};
    std::size_t capture_start_ = 0;
    std::uint64_t built_ = 0, terminals_ = 0, released_ = 0, built_frames_ = 0;
    unsigned last_build_vi_ = 0, lag_vi_ = 0;
    std::uint32_t sampled_ = 0, lagged_ = 0;
    bool lag_witness_ = false;
};

int native_stall_reset(const isle::rom::Snapshot& snapshot, const g::Resources& resources) {
    std::array<a::effects::Section, 8> sections;
    a::effects::Config effects;
    require(g::native_startup_effects(resources, sections, effects), "native GAME default effects configuration failed");
    std::cout << "native_stall leg=direct-session rom_sha1=" << isle::rom::digest_hex(snapshot.identity())
        << " vi_ns=" << native_vi_ns << " vi_bound_per_case=" << native_vi_bound
        << " contrast_vi_bound=" << contrast_vi_bound << " held_vis=" << hold_vis
        << " gameplay_updates=not_driven capture=checked_owned\n";
    NativeStallRun unchanged("unchanged", snapshot, resources, effects);
    NativeStallRun active("active-lease", snapshot, resources, effects);
    NativeStallRun after("after-terminal", snapshot, resources, effects);
    const std::array runs{&unchanged, &active, &after};
    for (auto* run : runs) {
        run->title();
        run->quiet_bootstrap();
    }
    require(unchanged.task_owner != active.task_owner && active.task_owner != after.task_owner &&
            unchanged.task_owner != after.task_owner, "Native contrast cases shared a task owner");

    const auto next_vi = [&] { for (auto* run : runs) { run->notify(); run->submit(); } };
    const auto build = [&] {
        const bool built = unchanged.build();
        require(active.build() == built && after.build() == built, "Native contrast cases disagreed on task admission");
        if (built) {
            const auto& baseline = unchanged.task();
            for (auto* run : {&active, &after}) {
                const auto& task = run->task();
                require(task.service_id == baseline.service_id && task.token.serial == baseline.token.serial &&
                        task.frame_count == baseline.frame_count, "Native control placement changed task time or quota");
            }
        }
        return built;
    };
    const auto execute = [&] { for (auto* run : runs) run->execute(); };
    const auto exact = [](auto first, auto second) {
        return std::equal(first.begin(), first.end(), second.begin(), second.end());
    };
    for (;;) {
        if (build()) {
            // Select the next genuine task after two audible releases, not
            // a fabricated active lease or a task chosen for its result.
            if (unchanged.signal_releases >= 2 && unchanged.session().bgm_playing(0)) break;
            require(exact(unchanged.acmd(), active.acmd()) && exact(unchanged.acmd(), after.acmd()),
                    "Native contrast cases published different Acmd before the volume request");
            execute();
            require(exact(unchanged.pcm(), active.pcm()) && exact(unchanged.pcm(), after.pcm()),
                    "Native contrast cases produced different terminal PCM before the volume request");
        }
        require(unchanged.vi < native_vi_bound / 2, "Native title never became active for the bounded contrast");
        next_vi();
    }
    const auto controlled_vi = unchanged.vi;
    active.lower_volume("control-on-executing");
    require(exact(unchanged.acmd(), active.acmd()) && exact(unchanged.acmd(), after.acmd()),
            "Native control changed the already-published Acmd");
    for (auto* run : runs) {
        // Cross the actual ordinal acceptance gate while the RSP lease is
        // still executing logically. The Machine call remains synchronous.
        run->notify();
        run->no_write();
        run->idle();
    }
    execute();
    after.lower_volume("control-after-terminal");
    require(exact(unchanged.acmd(), active.acmd()) && exact(unchanged.acmd(), after.acmd()) &&
            unchanged.signal() && exact(unchanged.pcm(), active.pcm()) && exact(unchanged.pcm(), after.pcm()),
            "Native staged control modified the active task's commands or actual audible PCM");
    for (auto* run : runs) run->submit();

    unsigned first_acmd_change = 0, first_pcm_change = 0;
    for (;;) {
        if (build()) {
            require(exact(active.acmd(), after.acmd()), "Native control placement changed subsequent Acmd bytes");
            if (!first_acmd_change && !exact(unchanged.acmd(), active.acmd())) first_acmd_change = unchanged.vi;
            execute();
            require(exact(active.pcm(), after.pcm()), "Native control placement changed subsequent terminal PCM bytes");
            if (!first_pcm_change && !exact(unchanged.pcm(), active.pcm())) first_pcm_change = unchanged.vi;
        }
        if (unchanged.vi - controlled_vi == contrast_vi_bound) break;
        next_vi();
    }
    require(first_acmd_change && first_pcm_change, "Native reduced title volume did not change Acmd and actual PCM within 16 VIs");
    std::cout << "native_stall event=contrast controlled_vi=" << controlled_vi << " acmd_change_vi=" << first_acmd_change
        << " pcm_change_vi=" << first_pcm_change << " active_task_exact=acmd+pcm later_control_exact=acmd+pcm\n";
    for (auto* run : runs) run->stall_reset_and_drain(snapshot, resources, effects);
    std::cout << "actual_native_stall_reset=passed cases=3 prefix_frames=" << stall_prefix
        << " held_vis=" << hold_vis << " capture=checked_owned original_or_device_parity=not_claimed\n";
    return EXIT_SUCCESS;
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    try {
        require(argc == 3, "usage: game-audio-rsp-smoke PRIVATE_ROM "
            "{PRIVATE_114_BYTE_STARTUP_POLE_INPUT|--all-songs|--native-stall-reset|--service-rollback"
            "|--csp-rollback|--finite-adpcm|--wet-bus-retirement|--synth-displacement"
            "|--synth-deferred-free|--finite-sfx-endpoint|--synth-sticky-controls|--typed-tied-deadline"
            "|--synth-ordinary-restart}");
        const auto snapshot = isle::rom::read_snapshot(std::filesystem::path(argv[1]));
        const auto mode = std::filesystem::path(argv[2]);
        if (mode == "--service-rollback") return service_rollback(snapshot);
        if (mode == "--csp-rollback") return csp_rollback(snapshot);
        if (mode == "--finite-adpcm") return finite_adpcm(snapshot);
        if (mode == "--wet-bus-retirement") return wet_bus_retirement(snapshot);
        if (mode == "--synth-displacement") return synth_displacement(snapshot);
        if (mode == "--synth-deferred-free") return synth_deferred_free(snapshot);
        if (mode == "--finite-sfx-endpoint") return finite_sfx_endpoint(snapshot);
        if (mode == "--synth-sticky-controls") return synth_sticky_controls(snapshot);
        if (mode == "--typed-tied-deadline") return typed_tied_deadline(snapshot);
        if (mode == "--synth-ordinary-restart") return synth_ordinary_restart(snapshot);
        auto hydrated = g::hydrate(snapshot); require(bool(hydrated), "actual ROM startup audio hydration failed");
        if (mode == "--all-songs") return all_songs(snapshot, hydrated.resources);
        if (mode == "--native-stall-reset") return native_stall_reset(snapshot, hydrated.resources);
        const auto numeric = poles(mode);
        std::array<a::effects::Section, 8> sections;
        a::effects::Config effects;
        require(g::native_startup_effects(hydrated.resources, sections, effects), "native GAME default effects configuration failed");
        std::array<bool,3> compared{};
        for (std::size_t i = 0; i < sections.size(); ++i) {
            if (!sections[i].pole) continue;
            const auto parameter = hydrated.resources.startup_effect_words[9+i*8];
            const auto index = static_cast<std::size_t>((parameter-0x5000)/0x1000);
            const auto& generated = *sections[i].pole;
            require(generated.gain == numeric[index].gain &&
                    generated.coefficients == numeric[index].coefficients,
                    "native mathematical pole expansion differs from independent numeric observation");
            compared[index] = true;
        }
        require(std::all_of(compared.begin(),compared.end(),[](bool value) { return value; }),
                "default graph did not compare every reached native pole input");
        const auto full = run(snapshot, hydrated.resources, effects, 0, false);
        const auto repeat = run(snapshot, hydrated.resources, effects, 0, false);
        require(differences(full, repeat) == 0, "restored actual startup/menu run is not deterministic");
        const auto no19 = run(snapshot, hydrated.resources, effects, 1, false);
        const auto no14 = run(snapshot, hydrated.resources, effects, 2, false);
        const auto no2c = run(snapshot, hydrated.resources, effects, 3, false);
        const auto changed = run(snapshot, hydrated.resources, effects, 0, true);
        const auto song19 = differences(full, no19), song14 = differences(full, no14), sfx2c = differences(full, no2c),
            controls = differences_before_stop(full, changed);
        require(song19 != 0 && song14 != 0 && sfx2c != 0 && controls != 0,
                "actual commands did not independently change both BGM contexts, SFX and control-produced audio");
        std::cout << "actual_startup_menu_audio=passed baseline_tasks=" << full.tasks << " runs=6 baseline_frames=" << full.samples.size() / 2
            << " changed_samples_song19=" << song19 << " song14=" << song14 << " SFX2C=" << sfx2c << " live_controls=" << controls
            << " restored_repeat=exact native_parameter_factory=private_observations_equal"
               " all_task_PCM_physical_owners=retired capture=checked_owned"
               " physical_device_probes=none W12_numerical_Original_or_hardware_parity=not_claimed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) { std::cerr << "game-audio-rsp-smoke: " << e.what() << '\n'; return EXIT_FAILURE; }
}

#ifndef ISLE_TEST_AUDIO_RSP_FINITE_SFX_HPP
#define ISLE_TEST_AUDIO_RSP_FINITE_SFX_HPP

// Included inside game_audio_rsp_smoke.cpp's anonymous namespace after its helpers.
int finite_sfx_endpoint(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::uint32_t rate = 32006, max_quota = 384;
    constexpr std::array<std::uint32_t, 5> quotas{96, 384, 128, 96, 16};
    constexpr std::array<std::uint32_t, 6> frontiers{0, 96, 480, 608, 704, 720};
    constexpr std::array<std::uint32_t, 4> history_words{
        0x0e000e00, 0xf200f200, 0x0a000a00, 0xf600f600,
    };
    constexpr auto state = Service::state_address; // Both arms have one physical slot.
    constexpr auto rs_state = state + 0x40, env_state = state + 0x80;

    f::Fixture fixture;
    auto& b = *fixture.bank;
    f::put32(b, 80, 1509);
    f::put32(b, 84, 7866);
    f::put32(b, 88, 4500);
    b[92] = std::byte{112};
    b[93] = std::byte{64};
    f::put32(b, 108, 32 * 9);
    f::put32(b, 116, 0);
    std::fill_n(b.begin() + 176, 32, std::byte{});
    auto& table = *fixture.table;
    table.resize(32 * 9);
    for (std::size_t block = 0; block < 32; ++block) {
        auto payload = block % 2 == 0 ? std::byte{0x44} : std::byte{0xcc};
        switch (block) {
        case 2: payload = std::byte{0x77}; break;
        case 14: payload = std::byte{0x99}; break;
        case 24: payload = std::byte{0x55}; break;
        case 30: payload = std::byte{0xbb}; break;
        }
        table[block * 9] = std::byte{0x90}; // Zero predictor, signed nibble times 512.
        std::fill_n(table.begin() + block * 9 + 1, 8, payload);
    }
    const auto bank = fixture.decode();
    require(bool(bank), "finite SFX authored bank did not hydrate");
    const auto make = [&] {
        return Service::create(std::span(&bank.asset, 1), {rate, 1, 1}, f::coefficients(), {a::effects::Routing::direct});
    };
    auto natural = make(), explicit_synth = make();
    require(bool(natural) && bool(explicit_synth), "finite SFX services did not initialize");
    const std::array services{natural.service.get(), explicit_synth.service.get()};
    std::array rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};
    std::array<a::SoundId, 2> sounds{};
    for (std::size_t arm = 0; arm < services.size(); ++arm) {
        require(Execution::initialize(&rsp[arm], services[arm]->rdram_words()), "finite SFX RSP borrower did not initialize");
        require(services[arm]->sound_id(f::selected(bank.asset), sounds[arm]), "finite SFX authored sound did not resolve");
    }
    a::PlayerId player_id{};
    require(services[0]->add_sound_player({.max_sounds = 1, .first_due = a::RawSampleTime{7}}, player_id),
            "finite SFX player registration failed");
    auto player = services[0]->player(player_id);
    a::sfx::SoundHandle handle{};
    require(player.stage_start(sounds[0], {0x6000, 0, 0, 0.5f}, handle), "finite SFX stage start failed");
    require(player.stage(), "finite SFX start publication failed");

    // Independent calendar at 32006 Hz, not converted by the code under test:
    // client us:  0       3018     16000     18750    21750
    // raw frame:  7        104       520       608      704
    // DSP frame:  0         96       512       608      704
    // Rounded callback deltas: 97, 416, 88, 96. Rounding absolute release
    // instead gives raw 607 (DSP 592). Release uses pitch 1.5 before the
    // coincident pitch 1.0 edit is consumed; it must still retire at 704.
    auto synth = services[1]->synth();
    a::WaveId wave{};
    a::VoiceHandle voice{};
    a::Allocation allocation{};
    require(services[1]->wave_id(sounds[1], wave), "finite SFX direct wave did not resolve");
    require(synth.create_voice(voice), "finite SFX direct voice creation failed");
    require(synth.allocate(voice, 5, {0}, allocation), "finite SFX direct voice allocation failed");
    require(allocation.binding.bound && allocation.binding.physical_slot == 0, "finite SFX direct voice not in slot zero");
    require(synth.start(voice, wave, {0.5f, {14112}, 0, 0}, {48}, {0}), "finite SFX direct attack failed");

    // SETBUFF gives each RESAMPLE's span. Check positions, not the number of
    // continuation visits: task-relative outer pulls can divide a steady span.
    const auto check_commands = [&](std::span<const std::uint32_t> acmd, std::size_t pull) {
        auto at = frontiers[pull];
        std::uint32_t count = 0, resampled = 0, origin = 0, target = 0;
        unsigned env_inits = 0;
        for (std::size_t i = 0; i < acmd.size(); i += 2) {
            const auto op = acmd[i], arg = acmd[i + 1];
            if (op >> 16 == 0x0800) count = (arg & 0xffffu) / 2u;
            if (op >> 16 == 0x0906) origin = op & 0xffffu;
            if (op >> 16 == 0x0902) target = op & 0xffffu;
            if (op >> 24 == 0x05) {
                const auto pitch = at < 512 ? 0x4000u : at < 608 ? 0xc000u : 0x8000u;
                const auto edge = at < 512 ? 512u : at < 608 ? 608u : 704u;
                require(resampled == 0 && count != 0 && at + count <= edge && at + count <= frontiers[pull + 1] &&
                        op == (0x05000000u | (at == 0 ? 0x00010000u : 0u) | pitch) && arg == rs_state,
                        "finite SFX resampler crossed a pitch edge or used the wrong pitch, INIT or state");
                resampled = count;
            }
            if (op >> 24 == 0x03) {
                const bool init = at == 0 || at == 96 || at == 608;
                require(count != 0 && count == resampled && at + count <= frontiers[pull + 1] &&
                        pull < history_words.size() &&
                        op == (init ? 0x03090000u : 0x03080000u) && arg == env_state,
                        "finite SFX envelope used the wrong span, INIT or state");
                if (init) {
                    require(origin == (at == 0 ? 1u : at == 96 ? 14111u : 4607u) &&
                            target == (at == 0 ? 14111u : at == 96 ? 4607u : 0u),
                            "finite SFX hard-left envelope origin or target differed");
                    ++env_inits;
                }
                at += count;
                resampled = 0;
            }
        }
        require(resampled == 0 && env_inits == (pull == 0 || pull == 1 || pull == 3 ? 1u : 0u) &&
                at == (pull < history_words.size() ? frontiers[pull + 1] : frontiers[pull]),
                "finite SFX envelope coverage did not match its live and retired tasks");
    };

    std::array<std::uint64_t, 2> owners{};
    a::VoiceHandle natural_voice{};
    std::uint64_t natural_epoch = 0;
    std::array<std::array<std::int16_t, max_quota * 2>, 2> storage{};
    unsigned terminals = 0, releases = 0;
    std::size_t compared_bytes = 0;
    for (std::size_t pull = 0; pull < quotas.size(); ++pull) {
        const auto frames = quotas[pull];
        const bool live = pull < history_words.size();
        require(synth.control_frontier().value == frontiers[pull], "finite SFX direct frontier differed");
        switch (pull) {
        case 1:
            require(synth.set_gain(voice, {4608}, {496}, {96}), "finite SFX direct decay failed");
            break;
        case 2:
            require(player.stage_pitch(handle, 1.5f), "finite SFX poll pitch staging failed");
            require(player.stage(), "finite SFX poll pitch publication failed");
            require(synth.set_pitch(voice, 1.5f, {512}), "finite SFX direct poll pitch failed");
            break;
        case 3:
            require(player.stage_pitch(handle, 1.0f), "finite SFX release pitch staging failed");
            require(player.stage(), "finite SFX release pitch publication failed");
            require(synth.set_gain(voice, {0}, {96}, {608}), "finite SFX direct release failed");
            require(synth.set_pitch(voice, 1.0f, {608}), "finite SFX direct release pitch failed");
            break;
        case 4:
            require(synth.stop(voice, {704}), "finite SFX direct stop failed");
            require(synth.free(voice, {704}), "finite SFX direct free failed");
            require(synth.destroy_voice(voice), "finite SFX direct descriptor destruction failed");
            break;
        }

        std::array<a::TaskView, 2> tasks{};
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            const auto id = pull + 1;
            require(service.build({id, 0, frames}, tasks[arm]), "finite SFX task build failed");
            require_owned_service_task(service, tasks[arm], id, frames, rate);
            if (pull == 0) owners[arm] = tasks[arm].token.owner;
            require(tasks[arm].token.owner == owners[arm], "finite SFX changed task owner across pulls");
        }
        require(owners[0] != owners[1], "finite SFX arms share a task owner");
        const auto natural_acmd = rdram_region(*services[0], tasks[0].command_address, tasks[0].command_bytes);
        require_exact(natural_acmd, rdram_region(*services[1], tasks[1].command_address, tasks[1].command_bytes),
                      "finite SFX Acmd word");
        check_commands(natural_acmd, pull);

        a::sfx::Status status{};
        require(player.status(handle, status), "finite SFX status query failed");
        require(status.active == live && status.bound == live && status.error == a::Error::none,
                "finite SFX did not stay bound through release and retire naturally at the endpoint");
        if (live) {
            a::BindingInfo binding{}, direct_binding{};
            require(services[0]->synth().binding(status.voice, binding), "finite SFX natural binding query failed");
            require(synth.binding(voice, direct_binding), "finite SFX direct binding query failed");
            if (pull == 0) {
                natural_voice = status.voice;
                natural_epoch = binding.epoch;
            }
            require(status.voice.owner == natural_voice.owner && status.voice.slot == natural_voice.slot &&
                    status.voice.generation == natural_voice.generation && binding.bound && binding.physical_slot == 0 &&
                    binding.epoch != 0 && binding.epoch == natural_epoch && direct_binding.bound &&
                    direct_binding.physical_slot == 0 && direct_binding.epoch == allocation.binding.epoch,
                    "finite SFX replaced a live descriptor or physical binding");
        }

        std::array<a::PcmView, 2> views{};
        const std::array pcm{std::span(storage[0]).first(frames * 2u), std::span(storage[1]).first(frames * 2u)};
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            views[arm] = execute_service_task(*services[arm], rsp[arm], tasks[arm]);
            ++terminals;
            require(services[arm]->copy_pcm(views[arm], pcm[arm]), "finite SFX owned terminal PCM copy failed");
        }
        require_exact(pcm[0], pcm[1], "finite SFX PCM sample");
        compared_bytes += pcm[0].size_bytes();
        require(std::ranges::any_of(pcm[0], [](auto sample) { return sample != 0; }) == live,
                "finite SFX live PCM was silent or its retired tail was audible");
        const auto adpcm = rdram_region(*services[0], state, 32);
        require_exact(adpcm, rdram_region(*services[1], state, 32), "finite SFX ADPCM32 history word");
        const auto rs = rdram_region(*services[0], rs_state, 12), direct_rs = rdram_region(*services[1], rs_state, 12);
        require_exact(rs.first(2), direct_rs.first(2), "finite SFX RS10 history word");
        require((rs[2] >> 16) == (direct_rs[2] >> 16), "finite SFX RS10 fraction differed");
        if (live) {
            // Cumulative consumption is 48/240/400/496 samples; the final
            // source block is untouched. Only the first 10 RS bytes are used.
            require(std::ranges::all_of(adpcm, [&](auto word) { return word == history_words[pull]; }) &&
                    (rs[2] >> 16) == 0, "finite SFX ADPCM history marker or integral resampler phase differed");
        }
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            require(services[arm]->release(views[arm].token), "finite SFX owned PCM release failed");
            require(!services[arm]->has_lease(), "finite SFX PCM release left a live lease");
            ++releases;
        }
    }
    require(!player.active(handle) && player.stage_pitch(handle, 0.5f) == a::Error::stale_handle &&
            services[0]->voices_retired() && services[1]->voices_retired(),
            "finite SFX natural endpoint retained control authority or live voices");

    // Native direct-Synth timing control only: no reset, replay, partition
    // equivalence, or Original parity claim. Each terminal has the shared
    // 10-million JIT-block-entry limit; each service owns 8 MiB of RDRAM.
    std::cout << "actual_finite_sfx_endpoint=passed expected_raw_frames=7,104,520,608,704 dsp_frames=0,96,512,608,704"
        << " tasks_per_arm=" << quotas.size() << " frames_per_arm=" << frontiers.back() << " max_quota=" << max_quota
        << " pcm_bytes_compared=" << compared_bytes << " exact_voice_state=ADPCM32+RS10"
        << " actual_terminals=" << terminals << " pcm_releases=" << releases
        << " original_parity=not_claimed reset_or_replay=not_claimed\n";
    return EXIT_SUCCESS;
}

#endif

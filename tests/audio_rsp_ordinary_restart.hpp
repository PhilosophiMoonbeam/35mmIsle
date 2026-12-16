#ifndef ISLE_TEST_AUDIO_RSP_ORDINARY_RESTART_HPP
#define ISLE_TEST_AUDIO_RSP_ORDINARY_RESTART_HPP

// Included by game_audio_rsp_smoke.cpp after its direct-service RSP helpers.
int synth_ordinary_restart(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::uint32_t rate = 32006, warm = 160, frames = 528;
    constexpr a::DirectParameters left{1.0f, {0x4800}, 0, 0}, right{1.0f, {0x6000}, 127, 0};

    // Finite zero-predictor notes: scale 9 times the signed nibble is
    // exactly +/-3584 in ADPCM history, without assuming resampler/ENV parity.
    const auto note = [](std::byte nibbles) {
        constexpr std::uint32_t blocks = 50;
        f::Fixture fixture;
        fixture.table->assign(blocks * 9, nibbles);
        f::put32(*fixture.bank, 108, blocks * 9);
        f::put32(*fixture.bank, 116, 0);
        std::fill_n(fixture.bank->begin() + 176, 32, std::byte{});
        for (std::size_t i = 0; i < fixture.table->size(); i += 9) (*fixture.table)[i] = std::byte{0x90};
        const auto bank = fixture.decode();
        require(bool(bank), "ordinary restart ADPCM note did not hydrate");
        return bank.asset;
    };
    const std::array banks{note(std::byte{0x77}), note(std::byte{0x99})};
    const auto coefficients = f::coefficients();
    const auto allocate = [](a::Synth synth, a::VoiceHandle voice, std::int16_t priority, a::ParamTime at) {
        a::Allocation allocation;
        require(synth.allocate(voice, priority, at, allocation), "ordinary restart allocation failed");
        require(allocation.binding.bound && allocation.displaced.owner == 0, "ordinary reuse displaced another voice");
        return allocation.binding;
    };
    const auto descriptor = [](a::Synth synth) {
        a::VoiceHandle handle;
        require(synth.create_voice(handle), "ordinary restart descriptor creation failed");
        return handle;
    };

    struct Case {
        std::uint32_t due, gap_begin;
        bool stopped;
    };
    using Pcm = std::array<std::int16_t, frames * 2>;
    const auto run = [&](Case scenario, Pcm& output) {
        auto made = Service::create(banks, {rate, 2, 5}, coefficients, {a::effects::Routing::direct});
        require(bool(made), "ordinary restart service did not initialize");
        auto& service = *made.service;
        Execution rsp{snapshot, nullptr, {}};
        require(Execution::initialize(&rsp, service.rdram_words()), "ordinary restart RSP borrower did not initialize");
        auto synth = service.synth();
        const auto wave = [&](unsigned index) {
            a::SoundId sound;
            a::WaveId id;
            require(service.sound_id(f::selected(banks[index]), sound), "ordinary restart note unavailable");
            require(service.wave_id(sound, id), "ordinary restart wave unavailable");
            return id;
        };
        const bool restart = scenario.due != 0;
        const auto old = descriptor(synth), neighbor = descriptor(synth);
        a::BindingInfo original{};
        const auto positive = wave(0);
        if (restart) {
            original = allocate(synth, old, 5, {});
            require(synth.start(old, positive, left, {}, {}), "ordinary restart old source failed to start");
        }
        const auto retained = allocate(synth, neighbor, 100, {});
        require(synth.start(neighbor, positive, right, {}, {}), "ordinary restart neighbor failed to start");
        const auto state = Service::state_address + original.physical_slot * Service::state_stride;
        const auto check_history = [&](std::uint32_t sample_pair, const char* message) {
            require(std::ranges::all_of(rdram_region(service, state, 32),
                                        [=](auto word) { return word == sample_pair; }), message);
        };
        const auto build = [&](std::uint64_t serial, std::uint32_t count, std::uint64_t end) {
            a::TaskView task;
            require(service.build({serial, 0, count}, task), "ordinary restart task build failed");
            require_owned_service_task(service, task, serial, count, rate);
            require(synth.control_frontier().value == end, "ordinary restart task changed the sample clock");
            return task;
        };
        const auto pull = [&](const a::TaskView& task, std::span<std::int16_t> destination) {
            const auto pcm = execute_service_task(service, rsp, task);
            require(service.copy_pcm(pcm, destination), "ordinary restart complete owned stereo copy failed");
            require(service.release(pcm.token), "ordinary restart PCM release failed");
            std::int16_t l, r;
            require(!service.has_lease() && service.read_pcm(pcm, 0, l, r) == a::Error::stale_task,
                    "ordinary restart PCM remained owned after release");
        };
        std::array<std::int16_t, warm * 2> initial{};
        const auto first = build(1, warm, warm);
        pull(first, initial);
        require(initial.back() > 0 && (restart ? initial[initial.size() - 2] > 0 : initial[initial.size() - 2] == 0),
                "ordinary restart warm-up did not produce the intended voices");
        if (restart) {
            check_history(0x0e000e00u, "old source never fed its physical ADPCM history");
            const a::ParamTime due{warm + scenario.due};
            const a::ParamTime reuse_at{scenario.stopped ? due.value : warm + 320u};
            if (scenario.stopped) require(synth.stop(old, due), "source-qualified Stop before ordinary Free failed");
            require(synth.free(old, reuse_at), "ordinary live Free failed");
            a::BindingInfo unbound;
            require(synth.binding(old, unbound), "ordinary Free lost its logical descriptor");
            require(!unbound.bound, "ordinary Free did not unbind the old descriptor");
            const auto incoming = descriptor(synth);
            const auto replacement = allocate(synth, incoming, 0, reuse_at);
            a::BindingInfo neighbor_after;
            require(synth.binding(neighbor, neighbor_after), "ordinary reuse lost the neighboring descriptor");
            require(replacement.physical_slot == original.physical_slot && replacement.epoch != original.epoch &&
                    neighbor_after.bound && neighbor_after.physical_slot == retained.physical_slot &&
                    neighbor_after.epoch == retained.epoch, "ordinary reuse did not transfer just the old physical binding");
            require(synth.start(incoming, wave(1), left, {}, due), "ordinary replacement Start staging failed");
        }

        const auto task = build(2, frames, warm + frames);
        require(task.token.owner == first.token.owner, "ordinary restart task owner changed after warm-up");
        if (restart) {
            // Each direct PCM SAVE closes the span containing both voices' DSP
            // visits. Check the omission before the actual RSP runs: silence
            // alone could hide an old chain still advancing under zero gain.
            const auto commands = rdram_region(service, task.command_address, task.command_bytes);
            const auto neighbor_state = Service::state_address + retained.physical_slot * Service::state_stride;
            struct Visits { unsigned adpcm = 0, rs = 0, env = 0, neighbor_env = 0; } visits;
            unsigned rs_flags = 0, env_flags = 0, neighbor_flags = 0;
            std::uint32_t begin = 0, bytes = 0;
            bool saw_start = false;
            for (std::size_t i = 0; i < commands.size(); i += 2) {
                const auto op = commands[i], address = commands[i + 1];
                const auto flags = (op >> 16) & 0xffu;
                switch (op >> 24) {
                case 8:
                    if (flags == 0) bytes = address & 0xffffu;
                    break;
                case 1:
                    if (address == state) ++visits.adpcm;
                    break;
                case 5:
                    if (address == state + 0x40) { ++visits.rs; rs_flags = flags; }
                    break;
                case 3:
                    if (address == state + 0x80) { ++visits.env; env_flags = flags; }
                    if (address == neighbor_state + 0x80) { ++visits.neighbor_env; neighbor_flags = flags; }
                    break;
                case 6: {
                    const auto end = begin + bytes / 4u;
                    require(address == task.pcm_address + begin * 4u && bytes % 4u == 0 && end > begin && end <= frames,
                            "ordinary restart PCM SAVEs did not cover contiguous stereo frames");
                    require(!(begin < scenario.due && end > scenario.due) &&
                            !(begin < scenario.gap_begin && end > scenario.gap_begin),
                            "ordinary restart DSP span crossed the omitted-prefix or Start boundary");
                    const bool gap = begin >= scenario.gap_begin && begin < scenario.due;
                    require(visits.neighbor_env == 1 && neighbor_flags == 8, "ordinary restart interrupted neighbor ENV");
                    if (gap) {
                        require(visits.adpcm == 0 && visits.rs == 0 && visits.env == 0,
                                "ordinary restart advanced old DSP during the omitted prefix");
                    } else {
                        const bool start = begin == scenario.due;
                        require(visits.rs == 1 && visits.env == 1 && env_flags == (start ? 9u : 8u) &&
                                rs_flags == (start && scenario.stopped ? 1u : 0u),
                                "ordinary restart ENV or live/stopped resampler history flags are wrong");
                        if (start) {
                            require(visits.adpcm != 0, "ordinary replacement did not decode at Start");
                            saw_start = true;
                        }
                    }
                    begin = end;
                    visits = {};
                    break;
                }
                }
            }
            require(begin == frames && saw_start, "ordinary restart lost a PCM span or scheduled Start");
        }
        pull(task, output);
        if (restart) check_history(0xf200f200u, "replacement never fed its physical ADPCM history");
    };

    // A separate neighbor-only chain supplies the exact stereo silence and
    // neighbor reference. Endpoint pans isolate it; constant unity-pitch
    // input keeps its warmed PCM independent of the restart subdivisions.
    Pcm solo{}, actual{};
    run({0, 0, false}, solo);
    for (std::uint32_t i = 0; i < frames; ++i)
        require(solo[i * 2] == 0 && solo[i * 2 + 1] > 0, "ordinary restart solo reference is not isolated and audible");
    for (const auto scenario : {Case{240, 160, false}, Case{320, 160, false},
                                Case{400, 320, false}, Case{240, 240, true}}) {
        run(scenario, actual);
        for (std::uint32_t i = 0; i < frames; ++i) {
            const auto l = i * 2, r = l + 1;
            require(actual[r] == solo[r], "ordinary restart changed the exact neighboring PCM");
            if (i < scenario.gap_begin)
                require(actual[l] > 0, "ordinary restart lost old-source PCM outside the omitted prefix");
            else if (i < scenario.due)
                require(actual[l] == solo[l], "ordinary restart prefix was not exactly neighbor-only stereo PCM");
            else if (i >= scenario.due + 16u)
                // Permit the causal resampler transition; it can retain old
                // samples in the live case and start with zeros when stopped.
                require(actual[l] < 0, "ordinary replacement did not sustain its authored negative PCM");
        }
    }
    std::cout << "actual_synth_ordinary_restart=passed live_offsets=240,320,400 stopped_offset=240"
        << " max_frames_per_task=528 actual_terminals=10 pcm_releases=10 neighbor_and_gap_pcm=exact"
        << " replacement_adpcm_history=exact original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#endif

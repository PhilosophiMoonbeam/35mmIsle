// Included inside the audio RSP smoke's anonymous namespace, after its helpers.
int synth_sticky_controls(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::size_t sticky = 0, sibling = 1;
    constexpr std::uint32_t rate = 32006, max_frames = 160, delay = 512;
    constexpr std::uint32_t steal = 16, pending_raw = 32, start_raw = 48;
    constexpr auto old_stop = steal + delay, fold = pending_raw + delay, restart = start_raw + delay;
    constexpr auto later_pitch_raw = start_raw + 16, later_pitch = later_pitch_raw + delay;
    constexpr auto pitch = restart + 32, pan = pitch + 16, gain = pan + 16, fx = gain + 32, stop = fx + 32;
    constexpr std::array ends{steal, 176u, 336u, 496u, fold, restart, 720u, 880u, 1040u, stop + delay, stop + delay + 16};
    constexpr std::array boundaries{old_stop, later_pitch, pitch, pan, gain, fx, stop,
                                    pitch + delay, pan + delay, gain + delay, fx + delay, stop + delay};
    constexpr a::DirectParameters old_note{1.0f, {0x1800}, 0, 0};
    constexpr a::DirectParameters request{1.0f, {0x1000}, 127, 0};
    constexpr a::DirectParameters folded{0.5f, {0x1000}, 0, 32};
    constexpr a::DirectParameters ordinary_note{0.5f, {0x2000}, 127, 32};

    // Zero-book finite ADPCM: 640 samples, alternating blocks of two levels
    // of the same sign. The ordinary voice and predecessor are positive;
    // the restarted voice is negative and has a pitch-sensitive waveform.
    const auto note = [](std::array<std::byte, 2> levels) {
        f::Fixture fixture;
        constexpr std::uint32_t blocks = 40;
        fixture.table->resize(blocks * 9);
        f::put32(*fixture.bank, 108, blocks * 9);
        f::put32(*fixture.bank, 116, 0);
        std::fill_n(fixture.bank->begin() + 176, 32, std::byte{});
        for (std::size_t block = 0; block < blocks; ++block) {
            auto frame = fixture.table->begin() + block * 9;
            *frame = std::byte{0x90};
            std::fill_n(frame + 1, 8, levels[block % 2]);
        }
        const auto bank = fixture.decode();
        require(bool(bank), "sticky controls ADPCM did not hydrate");
        return bank.asset;
    };
    const std::array banks{note({std::byte{0x77}, std::byte{0x55}}), note({std::byte{0x99}, std::byte{0xbb}})};
    const auto coefficients = f::coefficients();
    // Record the AUX send but return none of it, so changing FX mix also
    // changes the observed dry signal instead of recombining the two gains.
    const std::array sections{a::effects::Section{.output_samples = max_frames}};
    const auto make = [&] {
        return Service::create(banks, {rate, 2, 3, {448, delay}}, coefficients,
                               {a::effects::Routing::network, 2 * max_frames, sections});
    };
    auto deferred = make(), explicit_timing = make();
    require(bool(deferred) && bool(explicit_timing), "sticky controls services did not initialize");
    const std::array services{deferred.service.get(), explicit_timing.service.get()};
    std::array rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};
    struct Voices {
        a::VoiceHandle old, ordinary, next;
        std::array<a::WaveId, 2> waves;
        std::array<std::uint32_t, 2> states;
    };
    std::array<Voices, services.size()> voices;
    for (std::size_t arm = 0; arm < services.size(); ++arm) {
        auto& service = *services[arm];
        auto synth = service.synth();
        auto& v = voices[arm];
        require(Execution::initialize(&rsp[arm], service.rdram_words()), "sticky controls RSP borrower did not initialize");
        for (std::size_t i = 0; i < banks.size(); ++i) {
            a::SoundId sound;
            require(service.sound_id(f::selected(banks[i]), sound), "sticky controls sound unavailable");
            require(service.wave_id(sound, v.waves[i]), "sticky controls wave unavailable");
        }
        require(synth.create_voice(v.old), "predecessor descriptor failed");
        require(synth.create_voice(v.ordinary), "ordinary sibling descriptor failed");
        require(synth.create_voice(v.next), "replacement descriptor failed");
        a::Allocation allocation;
        require(synth.allocate(v.old, 0, {}, allocation), "predecessor binding failed");
        v.states[sticky] = Service::state_address + allocation.binding.physical_slot * Service::state_stride;
        require(synth.allocate(v.ordinary, 100, {}, allocation), "ordinary sibling binding failed");
        v.states[sibling] = Service::state_address + allocation.binding.physical_slot * Service::state_stride;
        require(synth.start(v.old, v.waves[0], old_note, {}, {}), "predecessor Start failed");
    }

    // Independent SETVOL anchors: endpoint Q15 pan maps gain g to g-1 and
    // zero; a retarget floors its silent origin to 1. Pairs are L then R,
    // origin then target. FX 32/96 use the fixture's authored linear table.
    struct Update { std::uint32_t at; std::size_t slot; std::array<std::uint16_t, 4> gains; bool changed_fx; };
    constexpr std::array updates{
        Update{restart, sticky, {4095, 8191, 1, 0}, false},
        Update{pan, sibling, {1, 8191, 8191, 0}, false},
        Update{gain, sibling, {8191, 16383, 1, 0}, false},
        Update{fx, sibling, {16383, 16383, 1, 0}, true},
        Update{pan + delay, sticky, {8191, 0, 1, 8191}, false},
        Update{gain + delay, sticky, {1, 0, 8191, 16383}, false},
        Update{fx + delay, sticky, {1, 0, 16383, 16383}, true}};
    const auto inspect = [&](std::span<const std::uint32_t> commands, std::uint32_t begin, std::uint32_t end) {
        const auto next_clear = [&](std::size_t i) {
            while (i < commands.size() && commands[i] != 0x02000440u) i += 2;
            return i;
        };
        auto first = next_clear(0);
        for (auto at = begin; at < end;) {
            require(first < commands.size(), "sticky controls render fragment missing");
            const auto boundary = std::ranges::upper_bound(boundaries, at);
            const auto until = boundary == boundaries.end() ? end : std::min(end, *boundary);
            require(commands[first + 1] == 2 * (until - at), "control changed the wrong absolute render boundary");
            const auto last = next_clear(first + 2);
            for (std::size_t slot = 0; slot < 2; ++slot) {
                const auto state = voices[0].states[slot];
                const bool predecessor = slot == sticky && at < old_stop;
                const auto offset = slot == sticky ? delay : 0u;
                const bool live = predecessor || (at >= restart && at < stop + offset);
                const auto update = std::ranges::find_if(updates, [&](const auto& row) { return row.at == at && row.slot == slot; });
                const bool fresh = at == restart || (predecessor && at == 0);
                const bool initialize_env = fresh || (predecessor && at == steal) || update != updates.end();
                const auto pitch_word = predecessor ? 0x8000u : at >= pitch + offset ? 0xc000u :
                    slot == sticky && at >= later_pitch ? 0x6000u : 0x4000u;
                unsigned resamples = 0, envelopes = 0;
                for (auto i = first; i < last; i += 2) {
                    const auto word = commands[i];
                    if (word >> 24 == 5 && commands[i + 1] == state + 0x40) {
                        ++resamples;
                        require(word == (0x05000000u | (fresh ? 0x10000u : 0u) | pitch_word),
                                "pitch changed before or after its binding-local boundary");
                    }
                    if (word >> 24 != 3 || commands[i + 1] != state + 0x80) continue;
                    ++envelopes;
                    require(word == (initialize_env ? 0x03090000u : 0x03080000u),
                            "envelope did not INIT on its exact control boundary");
                    if (update == updates.end()) continue;
                    require(i >= first + 14, "envelope INIT missing SETVOL operands");
                    const auto volume = commands.subspan(i - 14, 10);
                    const auto& [lf, lt, rf, rt] = update->gains;
                    require(volume[0] == (0x09060000u | lf) && volume[2] == (0x09020000u | lt) &&
                            volume[4] == (0x09040000u | rf) && volume[6] == (0x09000000u | rt),
                            "pan or gain did not use the expected channel origin and target");
                    require(volume[8] == (0x09080000u | (update->changed_fx ? 7998u : 24510u)) &&
                            volume[9] == (update->changed_fx ? 24768u : 8256u), "FX did not set the expected dry/AUX pair");
                    // 8191/4095 falls in the 8.5/16 log bucket with exponent 2:
                    // floor(((2.125)^(8/32) - 1) * 65535) = 0x3515.
                    if (at == restart) require(volume[3] == 0x00013515u, "pending gain did not start its 32-frame ramp at restart");
                }
                require(resamples == live && envelopes == live, "source rendered outside its expected restart/Stop interval");
            }
            first = last;
            at = until;
        }
        require(first == commands.size(), "sticky controls emitted an extra render fragment");
    };

    std::array<std::array<std::int16_t, max_frames * 2>, services.size()> samples;
    std::uint32_t begin = 0;
    for (std::size_t row = 0; row < ends.size(); ++row) {
        const auto end = ends[row], frames = end - begin;
        const a::ParamTime now{begin};
        std::array<a::TaskView, services.size()> tasks;
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            auto synth = service.synth();
            const auto& v = voices[arm];
            if (begin == steal) {
                if (arm == 0) {
                    a::Allocation allocation;
                    require(synth.allocate(v.next, 0, now, allocation), "active replacement binding failed");
                    require(synth.start(v.next, v.waves[1], request, {}, {start_raw}), "pending replacement Start failed");
                    // Queue after requesting Start, but due a full tick before
                    // it. Gain precedes final pan so it cannot cache old-pan gains.
                    require(synth.set_pitch(v.next, folded.pitch, {pending_raw}), "pending pitch failed");
                    require(synth.set_gain(v.next, {0x2000}, {32}, {pending_raw}), "pending gain failed");
                    require(synth.set_pan(v.next, folded.pan, {pending_raw}), "pending pan failed");
                    require(synth.set_fx_mix(v.next, folded.fx_mix, {pending_raw}), "pending FX failed");
                    require(synth.set_pitch(v.next, 0.75f, {later_pitch_raw}), "later pending pitch failed");
                } else {
                    require(synth.set_gain(v.old, {}, {448}, now), "reference predecessor ramp failed");
                    require(synth.stop(v.old, {old_stop}), "reference predecessor Stop failed");
                }
            }
            if (begin == restart) {
                if (arm == 1) {
                    a::Allocation allocation;
                    require(synth.free(v.old, now), "reference predecessor release failed");
                    require(synth.allocate(v.next, 0, now, allocation), "reference replacement binding failed");
                    require(synth.start(v.next, v.waves[1], folded, {}, now), "reference Start at final pan failed");
                    require(synth.set_gain(v.next, {0x2000}, {32}, now), "reference gain from final pan failed");
                    require(synth.set_pitch(v.next, 0.75f, {later_pitch}), "reference later pitch failed");
                }
                require(synth.start(v.ordinary, v.waves[0], ordinary_note, {}, now), "ordinary sibling Start failed");
                for (const auto slot : {sticky, sibling}) {
                    const auto handle = slot == sticky ? v.next : v.ordinary;
                    // Only the reference submits absolute, already-shifted
                    // times; the tested pair gets the same raw time per event.
                    const auto offset = arm == 1 && slot == sticky ? delay : 0u;
                    require(synth.set_pitch(handle, 1.5f, {pitch + offset}), "live pitch failed");
                    require(synth.set_pan(handle, slot == sticky ? 127 : 0, {pan + offset}), "live pan failed");
                    require(synth.set_gain(handle, {0x4000}, {32}, {gain + offset}), "live gain failed");
                    require(synth.set_fx_mix(handle, 96, {fx + offset}), "live FX failed");
                    require(synth.stop(handle, {stop + offset}), "live Stop failed");
                }
            }
            require(service.build({row + 1, 0, frames}, tasks[arm]), "sticky controls task did not build");
            require_owned_service_task(service, tasks[arm], row + 1, frames, rate);
            require(synth.control_frontier().value == end, "sticky controls task moved the wrong sample frontier");
        }
        require(tasks[0].token.owner != tasks[1].token.owner, "sticky controls arms shared a task owner");
        const auto commands = rdram_region(*services[0], tasks[0].command_address, tasks[0].command_bytes);
        inspect(commands, begin, end);
        require_exact(commands, rdram_region(*services[1], tasks[1].command_address, tasks[1].command_bytes),
                      "sticky versus explicit Acmd word");
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            const auto pcm = execute_service_task(service, rsp[arm], tasks[arm]);
            require(service.copy_pcm(pcm, std::span(samples[arm]).first(frames * 2u)), "sticky controls PCM copy failed");
            require(service.release(pcm.token), "sticky controls PCM release failed");
            require(!service.has_lease(), "sticky controls PCM release left a lease");
        }
        const auto actual = std::span(samples[0]).first(frames * 2u);
        require_exact(actual, std::span(samples[1]).first(frames * 2u), "sticky versus explicit stereo sample");
        if (begin == fold || begin == stop + delay)
            require(std::ranges::all_of(actual, [](auto sample) { return sample == 0; }), "inactive interval emitted PCM");
        if (begin == restart) {
            bool left = false, right = false;
            for (std::size_t i = 0; i < pitch - restart; ++i) {
                left |= actual[2 * i] < 0;
                right |= actual[2 * i + 1] > 0;
            }
            require(left && right, "restarted note and ordinary sibling did not reach their isolated channels");
        }
        if (end == stop + delay) {
            bool right = false;
            for (std::size_t i = fx + delay - begin; i < frames; ++i) right |= actual[2 * i + 1] < 0;
            require(right, "sticky note did not reach PCM in its last interval after ordinary Stop");
        }
        begin = end;
    }
    std::cout << "actual_synth_sticky_controls=passed actual_terminals=" << 2 * ends.size()
              << " pcm_releases=" << 2 * ends.size() << " max_frames_per_task=" << max_frames
              << " exact_stereo_samples=" << 2 * ends.back() << " pending_due=" << fold << " restart=" << restart
              << " later_pending_pitch=" << later_pitch << " ordinary_stop=" << stop << " delayed_stop=" << stop + delay
              << " original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

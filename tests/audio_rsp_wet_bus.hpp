// Included by game_audio_rsp_smoke.cpp after its direct-service helpers, inside
// the anonymous namespace. Actual terminals use the same bounded RSP borrower.
int wet_bus_retirement(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    namespace d = a::detail;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::uint32_t frames = 160, split = 64, bytes = frames * 2, rate = 32006, tasks = 6;
    constexpr std::array<std::uint32_t, 4> buses{0x440, 0x580, 0x6c0, 0x800};
    constexpr auto ring = d::effects_ring_address;
    constexpr std::uint32_t return_gain = 0x4000;
    constexpr std::size_t mixed = 0, dry_only = 1;

    // Finite, independently authored ADPCM sources. Sustain the hard-left dry
    // voice through five pulls and send two different hard-right sources only
    // on pulls 1 and 3. Neither wet voice is alive during its audible return.
    const auto authored_bank = [](std::uint32_t blocks, std::array<std::uint8_t, 2> nibbles) {
        f::Fixture fixture;
        fixture.table->resize(blocks * 9u);
        f::put32(*fixture.bank, 108, blocks * 9u);
        f::put32(*fixture.bank, 116, 0); // No loop.
        std::fill_n(fixture.bank->begin() + 176, 32, std::byte{}); // Zero predictor coefficients.
        for (std::uint32_t i = 0; i < blocks; ++i) {
            auto block = fixture.table->begin() + i * 9u;
            *block = std::byte{0x90};
            std::fill_n(block + 1, 8, std::byte{nibbles[i % 2u]});
        }
        auto bank = fixture.decode();
        require(bool(bank), "authored dry/wet bank did not hydrate");
        return bank.asset;
    };
    const std::array banks{authored_bank(50, {0x43, 0x65}), authored_bank(16, {0x77, 0x54}),
                           authored_bank(16, {0x99, 0xab})};
    const std::array sections{a::effects::Section{.output_samples = frames, .gain = return_gain}};
    const auto coefficients = f::coefficients();
    const auto make = [&] {
        return Service::create(banks, {rate, 2}, coefficients, {a::effects::Routing::network, 2 * frames, sections});
    };
    auto with_wet = make(), without_wet = make();
    require(bool(with_wet) && bool(without_wet), "paired dry/wet services did not initialize");
    const std::array services{with_wet.service.get(), without_wet.service.get()};
    std::array rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};
    for (std::size_t arm = 0; arm < services.size(); ++arm)
        require(Execution::initialize(&rsp[arm], services[arm]->rdram_words()), "dry/wet RSP borrower did not initialize");

    struct Voice {
        a::VoiceHandle handle;
        a::BindingInfo binding;
    };
    const auto start = [&](Service& service, std::size_t source, a::DirectParameters parameters, a::ParamTime at) {
        auto synth = service.synth();
        a::SoundId sound;
        a::WaveId wave;
        Voice voice;
        a::Allocation allocation;
        require(service.sound_id(f::selected(banks[source]), sound), "authored dry/wet sound unavailable");
        require(service.wave_id(sound, wave), "authored dry/wet wave unavailable");
        require(synth.create_voice(voice.handle), "dry/wet descriptor creation failed");
        require(synth.allocate(voice.handle, 100, at, allocation), "dry/wet allocation failed");
        require(allocation.binding.bound && allocation.binding.epoch != 0 && allocation.displaced.owner == 0,
                "dry/wet allocation was not fresh");
        voice.binding = allocation.binding;
        require(synth.start(voice.handle, wave, parameters, {}, at), "dry/wet voice start failed");
        return voice;
    };
    const auto retire = [](Service& service, Voice voice, a::ParamTime at) {
        auto synth = service.synth();
        require(synth.stop(voice.handle, at), "dry/wet voice stop failed");
        require(synth.free(voice.handle, at), "dry/wet physical free failed");
        require(synth.destroy_voice(voice.handle), "dry/wet unbound descriptor destruction failed");
    };
    constexpr a::DirectParameters dry{1.0f, {0x4800}, 0, 0};
    const std::array dry_voice{start(*services[mixed], 0, dry, {}), start(*services[dry_only], 0, dry, {})};
    require(dry_voice[mixed].binding.physical_slot == 0 && dry_voice[dry_only].binding.physical_slot == 0,
            "first dry voice did not bind the same physical slot in both arms");
    auto wet_voice = start(*services[mixed], 1, {0.5f, {0x6000}, 127, 127}, {});
    require(wet_voice.binding.physical_slot == 1, "wet voice did not bind adjacent physical slot");

    const auto check_commands = [&](const Service& service, const a::TaskView& task, bool send) {
        using Cmd = std::array<std::uint32_t, 2>;
        const bool has_dry = task.service_id < tasks;
        const bool first = task.service_id == 1;
        const std::size_t per_fragment = send ? 2 : 1;
        const std::size_t visits = has_dry ? 2 * per_fragment : 0;
        const auto send_address = ring + bytes * static_cast<std::uint32_t>((task.service_id - 1u) % 2u);
        const auto tap_address = ring + bytes * static_cast<std::uint32_t>(task.service_id % 2u);
        const std::array graph{
            Cmd{0x0c00da83u, 0x06c006c0u}, Cmd{0x0c005a82u, 0x080006c0u}, // Signed stereo downmix.
            Cmd{0x06000000u, send_address}, Cmd{0x04000000u, tap_address},
            Cmd{0x0c000000u | return_gain, 0x01400800u},
            Cmd{0x0c007fffu, 0x06c00440u}, Cmd{0x0c007fffu, 0x08000580u},
            Cmd{0x0d000000u, 0x04400580u}, Cmd{0x06000000u, task.pcm_address}};
        std::array<unsigned, buses.size()> clears{};
        std::size_t next = 0, resamples = 0, envelopes = 0;
        bool coefficients_set = false;
        Cmd previous{};
        const auto words = rdram_region(service, task.command_address, task.command_bytes);
        for (std::size_t i = 0; i < words.size(); i += 2) {
            const Cmd command{words[i], words[i + 1]};
            const auto [w0, w1] = command;
            const auto op = w0 >> 24;
            const auto slot = send && envelopes % per_fragment == 0 ? 1u : 0u;
            const bool init = envelopes < per_fragment && (slot == 1 || first);
            const auto state = Service::state_address + slot * Service::state_stride;
            if (next == 0 && op == 2) {
                for (std::size_t plane = 0; plane < buses.size(); ++plane) {
                    if ((w0 & 0xffffu) != buses[plane]) continue;
                    const auto count = !has_dry ? frames : (clears[plane] == 0 ? split : frames - split);
                    require(w1 == 2 * count, "shared bus clear did not cover its render fragment");
                    ++clears[plane];
                }
            }
            if (op == 5) {
                require(next == 0 && envelopes < visits && resamples == envelopes && w1 == state + 0x40 &&
                        (w0 & 0x00ff0000u) == (init ? 0x00010000u : 0u),
                        "shared bus resampler did not initialize or continue the expected physical slot");
                ++resamples;
            }
            if ((w0 & 0xffff0000u) == 0x09080000u) {
                const auto dry_gain = slot == 0 ? 0x7fffu : 0u;
                require(init && !coefficients_set && (w0 & 0xffffu) == dry_gain && w1 == 0x7fffu - dry_gain,
                        "starting voice did not set independent dry/AUX endpoints");
                coefficients_set = true;
            }
            if (op == 3) {
                require(next == 0 && envelopes < visits && resamples == envelopes + 1 &&
                        w1 == state + 0x80 && w0 == (init ? 0x03090000u : 0x03080000u) &&
                        coefficients_set == init && std::ranges::all_of(clears, [&](unsigned n) {
                            return n == 1 + envelopes / per_fragment;
                        }), "shared envelopes did not reach the cleared buses in descending physical order");
                ++envelopes;
                coefficients_set = false;
            }
            // A wrap may encode a zero-byte segment. Count the logical send
            // and tap, not the incidental DMA used to reach the ring boundary.
            const bool in_ring = w1 >= ring && w1 < ring + 2 * bytes;
            const bool send_save = op == 6 && in_ring && previous == Cmd{0x08000000u, (buses[2] << 16) | bytes};
            const bool tap_load = op == 4 && in_ring && previous == Cmd{0x08000140u, bytes};
            const bool pcm_save = op == 6 && w1 == task.pcm_address;
            if (op == 12 || op == 13 || send_save || tap_load || pcm_save) {
                require(envelopes == visits && next < graph.size() && command == graph[next] &&
                        (!pcm_save || previous == Cmd{0x08000000u, frames * 4}),
                        "outer pull did not execute one ordered shared downmix/ring/return/PCM path");
                ++next;
            }
            previous = command;
        }
        require(envelopes == visits && next == graph.size() && std::ranges::all_of(clears, [&](unsigned n) {
            return n == (has_dry ? 2u : 1u);
        }), "outer pull omitted a shared bus fragment or final output");
    };

    // Bounded Native ABI MIX calibration: both gains matched the same rule on
    // disjoint signed vectors (including negative ties and saturation).
    const auto mix_sample = [](std::int32_t dst, std::int32_t src, std::int32_t gain) {
        const auto biased = std::int64_t{32767} * dst + std::int64_t{gain} * src + 16384;
        return std::clamp<std::int64_t>(biased >> 15, -32768, 32767);
    };
    const auto bus_sample = [](std::span<const std::uint32_t> words, std::size_t frame) {
        const auto bits = (words[frame / 2] >> (frame % 2 == 0 ? 16 : 0)) & 0xffffu;
        return bits < 0x8000u ? static_cast<std::int32_t>(bits) : static_cast<std::int32_t>(bits) - 65536;
    };
    using Pcm = std::array<std::int16_t, frames * 2>;
    const auto nonzero = [](const auto& range) { return std::ranges::any_of(range, [](auto v) { return v != 0; }); };
    std::array<std::uint32_t, bytes / 4> previous_send{};
    std::array<std::int16_t, frames> first_tail{};
    unsigned terminals = 0;
    for (std::uint32_t id = 1; id <= tasks; ++id) {
        const a::ParamTime at{(id - 1u) * frames};
        const bool send = id == 1 || id == 3, tail = id == 2 || id == 4;
        if (tail) retire(*services[mixed], wet_voice, at);
        if (id == 3) {
            const auto replacement = start(*services[mixed], 2, {1.25f, {0x3800}, 127, 127}, at);
            require(replacement.binding.physical_slot == wet_voice.binding.physical_slot &&
                    replacement.binding.epoch != wet_voice.binding.epoch,
                    "new wet source did not freshly reuse the freed physical slot");
            wet_voice = replacement;
        }
        std::array<Pcm, 2> pcm;
        std::array<a::PcmView, 2> views;
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            if (id < tasks) {
                a::BindingInfo binding;
                require(service.synth().binding(dry_voice[arm].handle, binding), "continuous dry binding unavailable");
                require(binding.bound && binding.physical_slot == 0 && binding.epoch == dry_voice[arm].binding.epoch,
                        "wet slot retirement or reuse changed the neighbor's physical binding");
                // A real mid-pull pitch change stages all four buses, without
                // changing the dry control timeline between the two arms.
                require(service.synth().set_pitch(dry_voice[arm].handle, id % 2u ? 0.75f : 1.0f, {at.value + split}),
                        "dry pitch boundary failed");
            } else {
                retire(service, dry_voice[arm], at);
            }
            a::TaskView task;
            require(service.build({id, 0, frames}, task), "dry/wet service task did not build");
            require_owned_service_task(service, task, id, frames, rate);
            check_commands(service, task, arm == mixed && send);
            views[arm] = execute_service_task(service, rsp[arm], task);
            ++terminals;
            require(service.copy_pcm(views[arm], pcm[arm]), "owned dry/wet PCM copy failed");
        }
        require(views[mixed].token.owner != views[dry_only].token.owner, "dry/wet arms shared a task owner");
        if (send) {
            // The last blocks reached at 0.5x and 1.25x are uniformly +7 and
            // -7. With a zero predictor and 0x90 header they decode to ±3584.
            // A gain or pitch change alone cannot make a stale wave pass this.
            const auto history = rdram_region(*services[mixed],
                Service::state_address + wet_voice.binding.physical_slot * Service::state_stride, 32);
            const std::uint32_t expected = id == 1 ? 0x0e000e00u : 0xf200f200u;
            require(std::ranges::all_of(history, [=](auto word) { return word == expected; }),
                    "wet slot ADPCM32 history did not identify the authored source");
        }

        const auto plane = [&](std::size_t arm, std::uint32_t index) {
            return rdram_region(*services[arm], d::effects_staging_address + index * d::effects_plane_bytes, bytes);
        };
        if (id < tasks) {
            const auto dry_plane = plane(dry_only, 0);
            require_exact(plane(mixed, 0), dry_plane, "isolated pre-return dry-left word");
            require(nonzero(dry_plane.first(split / 2)) && nonzero(dry_plane.subspan(split / 2)) &&
                    !nonzero(plane(mixed, 1)) && !nonzero(plane(dry_only, 1)),
                    "hard-left dry plane did not survive both fragments in isolation");
            const auto wet_plane = plane(mixed, 3);
            require(!nonzero(plane(mixed, 2)) && !nonzero(plane(dry_only, 2)) && !nonzero(plane(dry_only, 3)) &&
                    nonzero(wet_plane.first(split / 2)) == send && nonzero(wet_plane.subspan(split / 2)) == send,
                    "right AUX plane did not isolate both fragments of each live send");
        }
        const auto tap = ring + bytes * (id % 2u);
        const auto send_address = ring + bytes * ((id - 1u) % 2u);
        require_exact(rdram_region(*services[mixed], tap, bytes), previous_send, "retained one-pull ring word");
        const auto written = rdram_region(*services[mixed], send_address, bytes);
        require(nonzero(written) == send && !nonzero(rdram_region(*services[dry_only], ring, 2 * bytes)),
                "shared ring send did not contain only the authored wet input");

        // Non-return pulls match the entire direct contrast. On return pulls,
        // predict independently from the aged ring and pre-return dry plane;
        // the first Q15 mix starts at zero, then the new value feeds both sides.
        if (!tail) {
            require_exact(pcm[mixed], pcm[dry_only], "no-return stereo PCM sample");
        } else {
            const auto dry_left = plane(dry_only, 0);
            for (std::size_t frame = 0; frame < frames; ++frame) {
                const auto wet = static_cast<std::int32_t>(mix_sample(0, bus_sample(previous_send, frame), return_gain));
                const auto expected_left = mix_sample(bus_sample(dry_left, frame), wet, 0x7fff);
                const auto expected_right = mix_sample(0, wet, 0x7fff);
                if (pcm[mixed][frame * 2] != expected_left || pcm[mixed][frame * 2 + 1] != expected_right)
                    throw std::runtime_error("calibrated stereo return differs at pull " + std::to_string(id) +
                        " frame " + std::to_string(frame));
            }
        }
        std::ranges::copy(written, previous_send.begin());

        std::array<bool, 2> dry_signal{}, left_changed{}, right_signal{};
        bool different_tail = false;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const auto left = frame * 2, right = left + 1;
            const auto fragment = frame < split ? 0u : 1u;
            require(pcm[dry_only][right] == 0, "dry-only contrast produced right PCM");
            dry_signal[fragment] |= pcm[dry_only][left] != 0;
            left_changed[fragment] |= pcm[mixed][left] != pcm[dry_only][left];
            right_signal[fragment] |= pcm[mixed][right] != 0;
            if (id == 2) first_tail[frame] = pcm[mixed][right];
            if (id == 4) different_tail |= first_tail[frame] != pcm[mixed][right];
        }
        require(dry_signal == std::array{id < tasks, id < tasks} &&
                left_changed == std::array{tail, tail} && right_signal == std::array{tail, tail} &&
                (id != 4 || different_tail), "PCM lacked the dry continuity, delayed stereo return, or distinct reused-source tail");
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            require(services[arm]->release(views[arm].token), "owned dry/wet PCM release failed");
            require(!services[arm]->has_lease(), "dry/wet task left a PCM lease");
        }
    }
    require(services[mixed]->voices_retired() && services[dry_only]->voices_retired(), "dry/wet arms did not retire");
    std::cout << "actual_wet_bus_retirement=passed frames_per_task=" << frames << " tasks_per_arm=" << tasks
        << " actual_terminals=" << terminals << " pcm_releases=" << terminals
        << " pre_return_dry_left=exact_5_pulls no_return_stereo_pcm=exact_4_pulls"
        << " delayed_stereo_returns=2 exact_calibrated_post_ring_stereo_samples=" << 4 * frames
        << " upstream_waveform_or_original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

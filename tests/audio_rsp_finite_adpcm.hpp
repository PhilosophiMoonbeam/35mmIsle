#ifndef ISLE_TEST_AUDIO_RSP_FINITE_ADPCM_HPP
#define ISLE_TEST_AUDIO_RSP_FINITE_ADPCM_HPP

// Included inside the audio RSP smoke's anonymous namespace, after its helpers.
int finite_adpcm(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::uint32_t frames = 16, pulls = 5, rate = 32006;
    constexpr std::uint32_t adpcm_bytes = 32, rs_offset = 0x40;
    constexpr std::size_t loop = 0, linear = 1;
    using Block = std::array<std::uint8_t, 8>;
    constexpr Block a_block{0x11, 0x11, 0x22, 0x22, 0x33, 0x33, 0x44, 0x44};
    constexpr Block b_block{0xff, 0xff, 0xee, 0xee, 0xdd, 0xdd, 0xcc, 0xcc};
    constexpr Block splice{0xff, 0xff, 0x22, 0x22, 0x33, 0x33, 0x44, 0x44};
    constexpr Block end{0xff, 0xff, 0xee, 0xee, 0xdd, 0xdd, 0, 0}, silence{};
    constexpr std::array looping{a_block, b_block};
    // At pitch 1.25, each 16-frame task is one outer pull of 20 source samples.
    // The first ends at sample 20. The second wraps twice before count 1 is
    // consumed: A[4:16], B[0:4], A[4:8]. The third takes A[8:16], B[0:12];
    // decoding the last block exhausts the source, so the next pull skips B's
    // cached tail. Bake that timeline into a wave with no loop at all.
    constexpr std::array expanded{a_block, splice, splice, end, silence, silence, silence};

    // A zero predictor and header 0x90 make every nibble a signed sample ×512.
    const auto pair = [](std::int16_t sample) -> std::uint32_t {
        const std::uint32_t bits = static_cast<std::uint16_t>(sample);
        return (bits << 16) | bits;
    };
    const auto history = [&](std::int16_t p, std::int16_t q, std::int16_t r, std::int16_t s) {
        return std::array{pair(p), pair(p), pair(q), pair(q), pair(r), pair(r), pair(s), pair(s)};
    };
    const auto a_history = history(512, 1024, 1536, 2048);
    const auto b_history = history(-512, -1024, -1536, -2048);
    const auto splice_history = history(-512, 1024, 1536, 2048);
    const auto end_history = history(-512, -1024, -1536, 0);
    const std::array<std::uint32_t, adpcm_bytes / 4> zero_history{};
    const std::array expected_adpcm{
        std::array{b_history, a_history, b_history, b_history, b_history},
        std::array{splice_history, splice_history, end_history, zero_history, zero_history},
    };
    const std::array rs_tail{pair(-512), pair(1024), pair(-1536), pair(0), pair(0)};

    const auto coefficients = f::coefficients();
    const auto make = [&](std::span<const Block> blocks, bool has_loop) {
        f::Fixture fixture;
        auto& bank_bytes = *fixture.bank;
        std::fill(bank_bytes.begin() + 176, bank_bytes.end(), std::byte{});
        if (has_loop) {
            f::put32(bank_bytes, 124, 4);
            f::put32(bank_bytes, 128, 20);
            f::put32(bank_bytes, 132, 1);
            for (std::size_t i = 0; i < a_history.size(); ++i)
                f::put32(bank_bytes, 136 + i * 4, a_history[i]);
        } else {
            f::put32(bank_bytes, 116, 0);
        }
        auto& table = *fixture.table;
        table.resize(blocks.size() * 9);
        f::put32(bank_bytes, 108, static_cast<std::uint32_t>(table.size()));
        std::size_t at = 0;
        for (const auto& block : blocks) {
            table[at++] = std::byte{0x90};
            for (const auto byte : block) table[at++] = std::byte{byte};
        }
        const auto bank = fixture.decode();
        require(bool(bank), "authored finite ADPCM bank did not hydrate");
        auto made = Service::create(std::span(&bank.asset, 1), {rate, 1, 1}, coefficients, {a::effects::Routing::direct});
        require(bool(made), "finite ADPCM service did not initialize");
        auto synth = made.service->synth();
        a::SoundId sound;
        a::WaveId wave;
        a::VoiceHandle voice;
        a::Allocation allocated;
        require(made.service->sound_id(f::selected(bank.asset), sound), "authored ADPCM sound unavailable");
        require(made.service->wave_id(sound, wave), "authored ADPCM wave unavailable");
        require(synth.create_voice(voice), "finite ADPCM voice creation failed");
        require(synth.allocate(voice, 1, {}, allocated), "finite ADPCM physical allocation failed");
        require(allocated.binding.bound && allocated.binding.physical_slot == 0, "single ADPCM voice did not bind");
        require(synth.start(voice, wave, {1.25f, {0x6000}}, {}, {}), "finite ADPCM start failed");
        return made;
    };
    auto looped = make(looping, true), unrolled = make(expanded, false);
    const std::array services{looped.service.get(), unrolled.service.get()};
    std::array rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};
    for (std::size_t arm = 0; arm < services.size(); ++arm)
        require(Execution::initialize(&rsp[arm], services[arm]->rdram_words()), "finite ADPCM RSP borrower initialization failed");

    std::array<std::uint64_t, services.size()> owners{};
    std::array<std::array<std::int16_t, frames * 2>, services.size()> pcm;
    std::uint32_t loop_history_address = 0;
    unsigned terminals = 0, releases = 0, loop_restores = 0;
    for (std::uint32_t pull = 0; pull < pulls; ++pull) {
        const std::uint64_t id = pull + 1;
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            a::TaskView task;
            require(service.build({id, 0, frames}, task), "finite ADPCM continuation did not build");
            require_owned_service_task(service, task, id, frames, rate);
            if (pull == 0) owners[arm] = task.token.owner;
            require(task.token.owner == owners[arm], "finite ADPCM continuation changed the task owner");

            constexpr auto state = Service::state_address; // Single bound physical slot.
            const auto acmd = rdram_region(service, task.command_address, task.command_bytes);
            unsigned setloops = 0, restores = 0, resamples = 0;
            for (std::size_t i = 0; i < acmd.size(); i += 2) {
                const auto command = acmd[i];
                if (command >> 24 == 0x0f) ++setloops;
                if ((command & 0xff020000u) == 0x01020000u) {
                    require(command == 0x01020000u && acmd[i + 1] == state && i >= 2 && acmd[i - 2] == 0x0f000000u,
                            "partial LOOP restore lost its immediate SETLOOP or bound decoder state");
                    const auto address = acmd[i - 1];
                    require(address >= Service::resource_address && address <= Service::rdram_bytes - adpcm_bytes &&
                            address % 8 == 0, "SETLOOP did not address aligned immutable resource history");
                    if (loop_history_address == 0) loop_history_address = address;
                    require(address == loop_history_address, "partial LOOP restores changed the declared history address");
                    require_exact(rdram_region(service, address, adpcm_bytes), a_history, "SETLOOP declared history word");
                    ++restores;
                }
                if (command >> 24 == 0x05) {
                    require(command == (pull == 0 ? 0x0501a000u : 0x0500a000u) && acmd[i + 1] == state + rs_offset,
                            "ADPCM task did not initialize then continue the bound 1.25 resampler");
                    ++resamples;
                }
            }
            require(restores == (arm == loop && pull == 1 ? 2u : 0u) && setloops == restores && resamples == 1,
                    "finite repeat was not restored twice in its sole wrapping pull");
            loop_restores += restores;

            const auto view = execute_service_task(service, rsp[arm], task);
            ++terminals;
            require(service.copy_pcm(view, pcm[arm]), "finite ADPCM owned PCM copy failed");
            require_exact(rdram_region(service, state, adpcm_bytes), expected_adpcm[arm][pull], "finite ADPCM history word");
            const auto rs = rdram_region(service, state + rs_offset, 12);
            require_exact(rs.first(2), std::array{rs_tail[pull], rs_tail[pull]}, "finite ADPCM resampler history word");
            require(rs[2] >> 16 == 0, "finite ADPCM resampler phase was not zero"); // Excludes the unused halfword.
            require(service.release(view.token), "finite ADPCM owned PCM release failed");
            require(!service.has_lease(), "finite ADPCM PCM release left a live lease");
            ++releases;
        }
        require(owners[loop] != owners[linear], "finite ADPCM services shared a task owner");
        require_exact(pcm[loop], pcm[linear], "finite ADPCM linear expansion PCM sample");
        const auto audible = [](auto sample) { return sample != 0; };
        if (pull == 0) require(std::ranges::any_of(pcm[loop], audible), "finite ADPCM initial PCM was silent");
        if (pull + 1 == pulls) require(std::ranges::none_of(pcm[loop], audible), "finite ADPCM was audible after exhaustion");
    }
    std::cout << "actual_finite_adpcm=passed frames_per_task=" << frames << " tasks_per_arm=" << pulls
        << " pcm_bytes=" << terminals * std::span(pcm[loop]).size_bytes()
        << " exact_voice_state=ADPCM32+RS10 loop_restores=" << loop_restores
        << " actual_terminals=" << terminals << " pcm_releases=" << releases << " original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#endif

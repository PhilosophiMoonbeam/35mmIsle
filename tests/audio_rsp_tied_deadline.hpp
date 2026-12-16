#ifndef ISLE_TEST_AUDIO_RSP_TIED_DEADLINE_HPP
#define ISLE_TEST_AUDIO_RSP_TIED_DEADLINE_HPP

// Included by game_audio_rsp_smoke.cpp after the direct-service RSP helpers.
int typed_tied_deadline(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::uint32_t rate = 32006, restart_frames = 16;
    constexpr a::RawSampleTime due{32};
    constexpr std::array<std::uint32_t, 2> quotas{32 + restart_frames, 32};
    constexpr std::uint8_t priority = 5;

    // Four non-looped ADPCM blocks per note. Zero predictors and scale 9
    // decode each nibble directly to +3584 (SFX) or -3584 (CSP).
    const auto note = [](std::byte payload) {
        f::Fixture fixture;
        auto& bank = *fixture.bank;
        auto& table = *fixture.table;
        table.assign(4 * 9, payload);
        for (std::size_t i = 0; i < table.size(); i += 9) table[i] = std::byte{0x90};
        f::put32(bank, 108, 4 * 9);
        f::put32(bank, 116, 0);
        std::fill(bank.begin() + 176, bank.end(), std::byte{});
        const auto decoded = fixture.decode();
        require(bool(decoded), "tied deadline authored note did not hydrate");
        return decoded.asset;
    };
    const std::array banks{note(std::byte{0x77}), note(std::byte{0x99})};
    const auto song = f::sequence({0, 0x90, 60, 100, 10, 100, 0xff, 0x2f});
    require(bool(song), "tied deadline single-note sequence did not hydrate");
    const auto coefficients = f::coefficients();

    // Match the exact CPU calendar contrast (32,32 vs 32,33), but compete
    // across the two player types. Register SFX first and CSP at the newer
    // slot/head. Equal priority lets the second callback take the only slot.
    // Tie: CSP starts, SFX steals. Rephase CSP only: SFX runs at earlier raw
    // 32, CSP steals at raw 33. Both deadlines still floor to DSP frame 32.
    for (const bool tied : {true, false}) {
        auto made = Service::create(banks, {rate, 1, 2, {16, restart_frames}}, coefficients,
                                    {a::effects::Routing::direct});
        require(bool(made), "tied deadline service did not initialize");
        auto& service = *made.service;
        Execution rsp{snapshot, nullptr, {}};
        require(Execution::initialize(&rsp, service.rdram_words()), "tied deadline RSP borrower did not initialize");

        a::PlayerId sfx_id, csp_id;
        require(service.add_sound_player({.max_sounds = 1, .priority = priority, .first_due = due}, sfx_id),
                "tied deadline SFX registration failed");
        require(service.add_sequence_player({.bank = banks[1], .sequences = song, .max_notes = 1, .first_due = due}, csp_id),
                "tied deadline CSP registration failed");
        auto sfx = service.player(sfx_id);
        auto csp = service.sequence_player(csp_id);
        a::SoundId sound;
        a::sfx::SoundHandle handle;
        require(service.sound_id(f::selected(banks[0]), sound), "tied deadline SFX note unavailable");
        require(sfx.stage_start(sound, {0x6000, 64, 0, 1.0f}, handle), "tied deadline SFX start staging failed");
        require(sfx.stage(), "tied deadline SFX start did not publish");
        require(csp.stage_sequence(0), "tied deadline CSP sequence staging failed");
        require(csp.stage_channel_priority(0, priority), "tied deadline CSP priority staging failed");
        require(csp.stage_play(), "tied deadline CSP play staging failed");
        require(csp.stage(), "tied deadline CSP controls did not publish");
        if (!tied) require(service.set_player_deadline(csp_id, {due.value + 1}), "CSP own deadline did not rephase");

        std::array<std::int16_t, quotas[0] * 2> storage;
        for (std::size_t pull = 0; pull < quotas.size(); ++pull) {
            const auto frames = quotas[pull];
            a::TaskView task;
            require(service.build({pull + 1, 0, frames}, task), "tied deadline task did not build");
            require_owned_service_task(service, task, pull + 1, frames, rate);

            a::sfx::Status sfx_status;
            a::csp::Status csp_status;
            require(sfx.status(handle, sfx_status), "tied deadline SFX status unavailable");
            require(csp.status(csp_status), "tied deadline CSP status unavailable");
            require(sfx_status.active && sfx_status.bound == tied &&
                    sfx_status.error == (tied ? a::Error::none : a::Error::unbound) &&
                    csp_status.playback == a::csp::Playback::playing && csp_status.active_notes == 1 &&
                    csp_status.bound_notes == (tied ? 0 : 1),
                    tied ? "equal raw deadline did not leave SFX owning the voice"
                         : "earlier raw SFX deadline did not leave CSP owning the voice");

            const auto view = execute_service_task(service, rsp, task);
            // The first chain renders through frame 48 despite the immediate
            // binding transfer; the next pull renders the replacement in P01.
            const bool positive = pull == 0 ? !tied : tied;
            std::array<std::uint32_t, 8> history;
            history.fill(positive ? 0x0e000e00u : 0xf200f200u);
            require_exact(rdram_region(service, Service::state_address, 32), history,
                          pull == 0 ? "first callback ADPCM32 history" : "winning callback ADPCM32 history");

            const auto pcm = std::span(storage).first(frames * 2);
            require(service.copy_pcm(view, pcm), "tied deadline terminal PCM copy failed");
            if (pull == 0) {
                constexpr std::array<std::int16_t, due.value * 2> silence{};
                require_exact(pcm.first(silence.size()), silence, "PCM before the shared DSP floor");
            } else {
                // Ignore resampler priming. Both centered channels must be
                // strictly audible with the sign of the replacement source.
                require(std::ranges::all_of(pcm.last<16>(), [positive](auto sample) {
                    return positive ? sample > 0 : sample < 0;
                }), "tied deadline winner did not reach audible PCM with its authored polarity");
            }
            require(service.release(view.token), "tied deadline PCM release failed");
            require(!service.has_lease(), "tied deadline PCM release left a lease live");
        }
    }

    // One authored CSP note and one SFX start, not whole BGM or Original
    // parity. Two 80-frame arms; one 8 MiB service resident at a time and
    // the shared 10-million JIT-block-entry limit per actual terminal.
    std::cout << "actual_typed_tied_deadline=passed raw_due=32/32,32/33 dsp_floor=32 restart_at=48"
        << " tied_winner=sfx+ rephased_winner=csp- exact_state=ADPCM32 actual_terminals=4 pcm_releases=4"
        << " whole_bgm_or_original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#endif

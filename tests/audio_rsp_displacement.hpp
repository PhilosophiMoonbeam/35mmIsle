// Included by game_audio_rsp_smoke.cpp inside its anonymous namespace, after
// the direct-service RSP helpers.
int synth_displacement(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr unsigned rate = 32006;
    constexpr std::uint16_t neighbor_slot = 0, inactive_slot = 1, active_slot = 2;
    constexpr std::int16_t low = 5, high = 100;
    constexpr a::ParamTime steal_at{32};

    // Zero predictors and matching loop histories make two unmistakable notes:
    // +3584 and -3584, including across the 32-sample loop.
    const auto note = [](std::byte nibbles, std::uint16_t sample) {
        f::Fixture fixture;
        std::fill(fixture.bank->begin() + 176, fixture.bank->end(), std::byte{});
        for (std::size_t i = 0; i < 16; ++i) f::put16(*fixture.bank, 136 + i * 2, sample);
        for (std::size_t i = 0; i < 18; i += 9) {
            (*fixture.table)[i] = std::byte{0x90};
            std::fill_n(fixture.table->begin() + i + 1, 8, nibbles);
        }
        const auto decoded = fixture.decode();
        require(bool(decoded), "displacement note did not hydrate");
        return decoded.asset;
    };
    const std::array banks{note(std::byte{0x77}, 0x0e00), note(std::byte{0x99}, 0xf200)};
    const auto coefficients = f::coefficients();
    const auto create = [&] { return Service::create(banks, {rate, 3, 6}, coefficients, {a::effects::Routing::direct}); };
    auto pressure = create(), solo = create();
    require(bool(pressure) && bool(solo), "displacement services did not initialize");
    auto& service = *pressure.service;
    auto& control = *solo.service;
    Execution rsp{snapshot, nullptr, {}}, control_rsp{snapshot, nullptr, {}};
    require(Execution::initialize(&rsp, service.rdram_words()) &&
            Execution::initialize(&control_rsp, control.rdram_words()), "displacement RSP borrowers did not initialize");

    const auto wave = [&](Service& owner, unsigned index) {
        a::SoundId sound;
        a::WaveId id;
        require(owner.sound_id(f::selected(banks[index]), sound), "displacement note unavailable");
        require(owner.wave_id(sound, id), "displacement wave unavailable");
        return id;
    };
    const auto voice = [](a::Synth synth) {
        a::VoiceHandle handle;
        require(synth.create_voice(handle), "displacement descriptor creation failed");
        return handle;
    };
    const auto allocate = [](a::Synth synth, a::VoiceHandle handle, std::int16_t priority, a::ParamTime time) {
        a::Allocation result;
        require(synth.allocate(handle, priority, time, result), "displacement allocation failed");
        return result;
    };
    auto synth = service.synth(), clean = control.synth();
    const auto neighbor = voice(synth), inactive = voice(synth), active = voice(synth);
    const auto incoming = voice(synth), other_incoming = voice(synth), contender = voice(synth);
    const auto solo_note = voice(clean);
    const auto neighbor_lease = allocate(synth, neighbor, high, {}).binding;
    const auto initial_inactive = allocate(synth, inactive, low, {}).binding;
    const auto active_lease = allocate(synth, active, low, {}).binding;
    require(synth.free(inactive, {}), "inactive slot did not enter ordinary reuse");
    const auto inactive_lease = allocate(synth, inactive, low, {}).binding;
    require(neighbor_lease.physical_slot == neighbor_slot && active_lease.physical_slot == active_slot &&
            initial_inactive.physical_slot == inactive_slot && inactive_lease.physical_slot == inactive_slot &&
            inactive_lease.epoch != initial_inactive.epoch, "displacement fixture needs the oldest low-priority owner above the younger slot");
    allocate(clean, solo_note, high, {});

    // The right-only note is never displaced. Direct routing and endpoint pan
    // isolate it from both left notes; the kill's normalized right origin (1)
    // also rounds to zero against the old note's small positive samples.
    constexpr a::DirectParameters right{1.0f, {16384}, 127}, left{1.0f, {4097}, 0};
    require(synth.start(neighbor, wave(service, 0), right, {}, {}), "neighbor start failed");
    require(clean.start(solo_note, wave(control, 0), right, {}, {}), "solo control start failed");
    require(synth.start(active, wave(service, 0), left, {}, {}), "old active note start failed");

    enum class Phase { warm, kill, tail, restart, drain };
    constexpr auto state_of = [](std::uint16_t slot) { return Service::state_address + slot * Service::state_stride; };
    std::uint64_t serial = 0;
    const auto pull = [&](unsigned frames, Phase phase) {
        ++serial;
        const auto build = [&](Service& owner) {
            a::TaskView view;
            require(owner.build({serial, 0, frames}, view), "displacement task did not build");
            require_owned_service_task(owner, view, serial, frames, rate);
            return view;
        };
        const auto task = build(service), solo_task = build(control);
        if (phase != Phase::drain) {
            struct Visit { unsigned adpcm = 0, adpcm_init = 0, resample = 0, resample_init = 0, env = 0, env_init = 0; };
            std::array<Visit, 2> visits{};
            std::uint32_t zero_left_rate = 0;
            const auto commands = rdram_region(service, task.command_address, task.command_bytes);
            for (std::size_t i = 0; i < commands.size(); i += 2) {
                const auto op = commands[i], address = commands[i + 1];
                if (op == 0x09020000u) zero_left_rate = address;
                const bool init = (op & 0x00ff0000u) == 0x00010000u;
                for (std::size_t n = 0; n < visits.size(); ++n) {
                    const auto state = n == 0 ? state_of(active_slot) : state_of(inactive_slot);
                    auto& visit = visits[n];
                    if ((op >> 24) == 1 && address == state) { ++visit.adpcm; visit.adpcm_init += init; }
                    if ((op >> 24) == 5 && address == state + 0x40) { ++visit.resample; visit.resample_init += init; }
                    if ((op >> 24) == 3 && address == state + 0x80) {
                        ++visit.env;
                        visit.env_init += (op & 0x00010000u) != 0;
                    }
                }
            }
            const auto& old = visits[0];
            const auto& idle = visits[1];
            const bool fresh = phase == Phase::warm || phase == Phase::restart;
            require(old.adpcm != 0 && old.resample == 1 && old.env == 1 &&
                    old.adpcm_init == fresh && old.resample_init == fresh &&
                    old.env_init == (fresh || phase == Phase::kill), "active physical slot lost its old chain or replacement INIT");
            if (phase == Phase::restart) {
                require(idle.adpcm_init == 1 && idle.resample == 1 && idle.resample_init == 1 &&
                        idle.env == 1 && idle.env_init == 1, "inactive displaced slot did not INIT at +512");
            } else {
                require(idle.adpcm == 0 && idle.resample == 0 && idle.env == 0, "inactive displaced slot emitted a kill or started before +512");
            }
            // The test gain yields left origin 4096. The first authored log
            // midpoint gives ratio 17/65536 to the zero-target floor (1).
            // floor(65535 * (17/65536)^(8/448)) = 0xdce6, not a PCM snap at +448.
            if (phase == Phase::kill) require(zero_left_rate == 0xdce6, "active kill did not author the 448-frame ramp");
        }
        const auto pcm = execute_service_task(service, rsp, task);
        const auto expected = execute_service_task(control, control_rsp, solo_task);
        std::int16_t lowest = 0, highest = 0;
        bool right_played = false;
        for (unsigned i = 0; i < frames; ++i) {
            std::int16_t l, r, solo_l, solo_r;
            require(service.read_pcm(pcm, i, l, r), "displacement PCM lease read failed");
            require(control.read_pcm(expected, i, solo_l, solo_r), "solo PCM lease read failed");
            require(solo_l == 0 && r == solo_r, "displacement changed the isolated retained neighbor channel");
            right_played |= solo_r != 0;
            lowest = std::min(lowest, l);
            highest = std::max(highest, l);
        }
        if (phase != Phase::drain) require(right_played, "retained neighbor control was silent");
        require(service.release(pcm.token), "displacement PCM release failed");
        require(control.release(expected.token), "solo PCM release failed");
        require(!service.has_lease() && !control.has_lease(), "displacement left a PCM lease live");
        return std::array{lowest, highest};
    };

    require(pull(32, Phase::warm)[1] > 0, "old source never reached retained PCM before displacement");
    a::Allocation rejected;
    require(synth.allocate(contender, low - 1, steal_at, rejected) == a::Error::voice_unavailable,
            "below-minimum priority displaced a live binding");
    const auto first = allocate(synth, incoming, low, steal_at);
    const auto second = allocate(synth, other_incoming, low, steal_at);
    const auto transfer = [&](a::Allocation result, a::VoiceHandle victim, a::BindingInfo old_lease, a::VoiceHandle next) {
        a::BindingInfo unbound, bound;
        require(synth.binding(victim, unbound), "displaced logical owner lost its handle");
        require(synth.binding(next, bound), "replacement binding query failed");
        require(result.displaced.owner == victim.owner && result.displaced.generation == victim.generation &&
                result.displaced.slot == victim.slot && !unbound.bound && bound.bound &&
                result.binding.physical_slot == old_lease.physical_slot && bound.physical_slot == old_lease.physical_slot &&
                result.binding.epoch == bound.epoch && bound.epoch != old_lease.epoch,
                "equal-priority victim order or immediate physical lease transfer is wrong");
    };
    transfer(first, active, active_lease, incoming);
    transfer(second, inactive, inactive_lease, other_incoming);
    require(synth.allocate(contender, low, steal_at, rejected) == a::Error::voice_unavailable,
            "a displaced binding remained eligible at equal priority");
    a::BindingInfo retained;
    require(synth.binding(neighbor, retained), "neighbor binding query failed");
    require(retained.bound && retained.physical_slot == neighbor_slot && retained.epoch == neighbor_lease.epoch,
            "priority pressure changed the retained neighbor lease");
    const auto replacement = wave(service, 1);
    require(synth.start(incoming, replacement, left, {}, steal_at), "active replacement request failed");
    require(synth.start(other_incoming, replacement, left, {}, steal_at), "inactive replacement request failed");

    const auto early = pull(160, Phase::kill)[1];
    pull(160, Phase::tail);
    pull(112, Phase::tail);
    const auto old_still_feeds_resampler = [&] {
        constexpr std::array positive_history{0x0e000e00u, 0x0e000e00u};
        require_exact(rdram_region(service, state_of(active_slot) + 0x40, 8), positive_history,
                      "old source resampler history at the displacement boundary");
    };
    const auto before_448 = pull(16, Phase::tail)[1]; // +432 to +448
    old_still_feeds_resampler();
    const auto after_448 = pull(64, Phase::tail)[1];  // +448 to +512, still the old chain
    old_still_feeds_resampler();
    require(early > before_448 && early > after_448, "448-frame kill did not attenuate the retained old note");
    const auto history_is = [&](std::uint16_t slot, std::uint32_t samples) {
        return std::ranges::all_of(rdram_region(service, state_of(slot), 32),
                                   [=](auto word) { return word == samples; });
    };
    require(history_is(active_slot, 0x0e000e00u), "old positive source history did not survive through +512");
    require(pull(16, Phase::restart)[0] < 0 && history_is(active_slot, 0xf200f200u) && history_is(inactive_slot, 0xf200f200u),
            "+512 did not execute both negative replacement sources in their own histories");

    const auto end = synth.control_frontier();
    const auto retire = [&](a::Synth owner, a::VoiceHandle handle) {
        require(owner.stop(handle, end), "displacement teardown stop failed");
        require(owner.free(handle, end), "displacement teardown free failed");
    };
    for (const auto handle : {neighbor, incoming, other_incoming}) retire(synth, handle);
    retire(clean, solo_note);
    for (const auto frames : {160u, 160u, 160u, 32u}) pull(frames, Phase::drain);
    require(service.voices_retired() && control.voices_retired(), "displacement left a physical or task owner live");
    for (const auto handle : {neighbor, inactive, active, incoming, other_incoming, contender})
        require(synth.destroy_voice(handle), "displacement descriptor did not retire");
    require(clean.destroy_voice(solo_note), "solo descriptor did not retire");
    std::cout << "actual_synth_displacement=passed tasks_per_arm=" << serial
              << " kill_frames=448 restart_frames=512 neighbor_pcm=exact original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#ifndef ISLE_TEST_AUDIO_RSP_DEFERRED_FREE_HPP
#define ISLE_TEST_AUDIO_RSP_DEFERRED_FREE_HPP

// Included inside the audio RSP smoke's anonymous namespace, after its helpers.
int synth_deferred_free(const isle::rom::Snapshot& snapshot) {
    namespace f = isle::audio_test;
    using Service = a::AudioService;
    using Execution = isle::private_audio::Execution;
    constexpr std::size_t deferred = 0, ordinary = 1;
    constexpr std::uint32_t rate = 32006, max_frames = 160, tick = 16, delay = 512;
    constexpr std::uint32_t transfer_at = 160, free_at = 192, ordinary_start = 208;
    constexpr auto old_stop = transfer_at + delay, reclaim = free_at + delay, before_reclaim = reclaim - tick;
    constexpr auto deferred_start = transfer_at + tick, late_pan = ordinary_start + delay, cleanup = late_pan + 32;
    constexpr std::array ends{transfer_at, free_at, 352u, 512u, old_stop, before_reclaim, reclaim,
                              late_pan, cleanup, cleanup + tick};
    constexpr a::DirectParameters left{1.0f, {0x6000}, 0, 0}, right{1.0f, {0x6000}, 127, 0};

    // The original chain, neighbor, and final reuse have positive samples;
    // playing the canceled source instead produces negative samples. No loops
    // or resource-dependent retirement can shorten the positive control.
    const auto authored_bank = [](std::byte nibbles) {
        constexpr std::uint32_t blocks = 50;
        f::Fixture fixture;
        fixture.table->assign(blocks * 9, nibbles);
        f::put32(*fixture.bank, 108, blocks * 9);
        f::put32(*fixture.bank, 116, 0);
        std::fill_n(fixture.bank->begin() + 176, 32, std::byte{});
        for (std::size_t i = 0; i < fixture.table->size(); i += 9) (*fixture.table)[i] = std::byte{0x90};
        auto bank = fixture.decode();
        require(bool(bank), "deferred Free ADPCM bank did not hydrate");
        return bank.asset;
    };
    const std::array banks{authored_bank(std::byte{0x77}), authored_bank(std::byte{0x99})};
    const auto coefficients = f::coefficients();
    const auto make = [&] {
        return Service::create(banks, {rate, 2, 3, {448, delay}}, coefficients, {a::effects::Routing::direct});
    };
    auto stolen = make(), fresh = make();
    require(bool(stolen) && bool(fresh), "paired deferred/ordinary Free services did not initialize");
    const std::array services{stolen.service.get(), fresh.service.get()};
    std::array rsp{Execution{snapshot, nullptr, {}}, Execution{snapshot, nullptr, {}}};
    struct Voices {
        a::VoiceHandle old, neighbor, canceled, reuse;
        a::BindingInfo old_binding, neighbor_binding, canceled_binding;
        std::array<a::WaveId, 2> waves;
    };
    std::array<Voices, services.size()> voices;
    for (std::size_t arm = 0; arm < services.size(); ++arm) {
        auto& service = *services[arm];
        auto synth = service.synth();
        auto& v = voices[arm];
        require(Execution::initialize(&rsp[arm], service.rdram_words()), "deferred Free RSP borrower did not initialize");
        for (std::size_t i = 0; i < banks.size(); ++i) {
            a::SoundId sound;
            require(service.sound_id(f::selected(banks[i]), sound), "deferred Free sound was not cataloged");
            require(service.wave_id(sound, v.waves[i]), "deferred Free wave was not cataloged");
        }
        const auto start = [&](a::VoiceHandle& handle, std::int16_t priority, a::DirectParameters parameters) {
            a::Allocation allocation;
            require(synth.create_voice(handle), "initial Free case descriptor creation failed");
            require(synth.allocate(handle, priority, {}, allocation), "initial Free case allocation failed");
            require(synth.start(handle, v.waves[0], parameters, {}, {}), "initial Free case start failed");
            return allocation.binding;
        };
        v.old_binding = start(v.old, 1, right);
        v.neighbor_binding = start(v.neighbor, 100, left);
        // This ordinary neighbor change deliberately meets the canceled delayed
        // Start deadline, not canceled Free's physical-reuse deadline.
        require(synth.set_gain(v.neighbor, {0x3000}, {}, {before_reclaim}), "neighbor gain control failed");
    }

    const auto check_unbound = [](a::Synth synth, a::VoiceHandle handle) {
        a::BindingInfo binding;
        require(synth.binding(handle, binding) == a::Error::none && !binding.bound,
                "Free did not immediately unbind the live descriptor");
    };
    std::array<std::array<std::int16_t, max_frames * 2>, services.size()> pcm;
    std::array<std::uint64_t, services.size()> owners{};
    std::uint32_t begin = 0, terminals = 0, releases = 0;
    std::int16_t neighbor_before_gain = 0;
    for (std::size_t row = 0; row < ends.size(); ++row) {
        const auto end = ends[row];
        const auto frames = end - begin;
        const a::ParamTime now{begin};
        for (std::size_t arm = 0; arm < services.size(); ++arm) {
            auto& service = *services[arm];
            auto synth = service.synth();
            auto& v = voices[arm];
            const bool delayed = arm == deferred;
            if (begin == transfer_at) {
                if (!delayed) require(synth.free(v.old, now), "ordinary active Free failed");
                require(synth.create_voice(v.canceled), "pending Start descriptor creation failed");
                a::Allocation allocation;
                require(synth.allocate(v.canceled, 1, now, allocation), "pending Start allocation failed");
                require(allocation.binding.bound && allocation.binding.physical_slot == v.old_binding.physical_slot &&
                        allocation.binding.epoch != v.old_binding.epoch, "pending Start did not take the original physical slot");
                if (delayed) {
                    require(allocation.displaced.owner == v.old.owner && allocation.displaced.slot == v.old.slot &&
                            allocation.displaced.generation == v.old.generation, "delayed arm did not displace the active voice");
                } else {
                    require(allocation.displaced.owner == 0, "ordinary Free was not immediately reusable without displacement");
                }
                v.canceled_binding = allocation.binding;
                check_unbound(synth, v.old);
                require(synth.start(v.canceled, v.waves[1], right, {}, {delayed ? deferred_start : ordinary_start}),
                        "replacement Start did not queue");
                require(synth.set_pan(v.canceled, 0, {ordinary_start}), "pending Start pan did not queue");
            }
            if (begin == free_at) {
                // No Stop on this handle in either arm: Free must invalidate
                // the Start while the deferred physical obligation remains.
                require(synth.free(v.canceled, now), "Free after pending Start failed");
                check_unbound(synth, v.canceled);
                require(synth.set_pan(v.canceled, 0, now) == a::Error::unbound, "freed descriptor still controlled the slot");
                require(synth.destroy_voice(v.canceled), "freed descriptor destruction failed");
                require(synth.create_voice(v.reuse), "descriptor reuse creation failed");
                require(v.reuse.slot == v.canceled.slot && v.reuse.generation != v.canceled.generation,
                        "recycled descriptor did not change generation");
            }
            if ((begin == free_at && !delayed) || (begin == reclaim && delayed)) {
                a::Allocation allocation;
                require(synth.allocate(v.reuse, 0, now, allocation), "slot was not reusable at its Free boundary");
                require(allocation.binding.bound && allocation.binding.physical_slot == v.canceled_binding.physical_slot &&
                        allocation.binding.epoch != v.canceled_binding.epoch && allocation.displaced.owner == 0,
                        "Free did not make the original slot a fresh low-priority allocation");
            }
            if (delayed && (begin == free_at || begin == before_reclaim)) {
                a::Allocation allocation;
                require(synth.allocate(v.reuse, 0, now, allocation) == a::Error::voice_unavailable,
                        "deferred Free became reusable before Free +512");
                check_unbound(synth, v.reuse);
                require(!service.has_lease() && synth.control_frontier().value == begin,
                        "failed admission published work or advanced the clock");
            }
            if (begin == reclaim) {
                require(synth.start(v.reuse, v.waves[0], right, {}, now), "fresh reuse did not start at reclaim");
                require(synth.set_pan(v.canceled, 0, now) == a::Error::stale_handle,
                        "destroyed handle controlled its recycled descriptor");
            }
            if (begin == cleanup) {
                for (const auto handle : {v.reuse, v.neighbor}) {
                    require(synth.stop(handle, now), "Free case cleanup Stop failed");
                    require(synth.free(handle, now), "Free case cleanup Free failed");
                    require(synth.destroy_voice(handle), "Free case cleanup descriptor destruction failed");
                }
                require(synth.destroy_voice(v.old), "original unbound descriptor destruction failed");
            } else {
                a::BindingInfo binding;
                require(synth.binding(v.neighbor, binding) == a::Error::none && binding.bound &&
                        binding.physical_slot == v.neighbor_binding.physical_slot && binding.epoch == v.neighbor_binding.epoch,
                        "Free changed the unaffected neighbor's binding");
            }

            a::TaskView task;
            require(service.build({row + 1, 0, frames}, task), "deferred Free task did not build");
            require_owned_service_task(service, task, row + 1, frames, rate);
            if (row == 0) owners[arm] = task.token.owner;
            require(task.token.owner == owners[arm] && synth.control_frontier().value == end,
                    "deferred Free task lost its owner or absolute sample boundary");
            if (delayed && begin >= free_at && end <= reclaim) {
                const auto state = Service::state_address + v.canceled_binding.physical_slot * Service::state_stride;
                const auto commands = rdram_region(service, task.command_address, task.command_bytes);
                bool adpcm = false, resampler = false, envelope = false;
                for (std::size_t i = 0; i < commands.size(); i += 2) {
                    const auto opcode = commands[i] >> 24;
                    const auto address = commands[i + 1];
                    adpcm |= opcode == 1 && address == state;
                    resampler |= opcode == 5 && address == state + 0x40;
                    envelope |= opcode == 3 && address == state + 0x80;
                }
                if (end <= old_stop)
                    require(adpcm && resampler && envelope, "Free interrupted the still-owned stolen DSP tail");
                else
                    require(!adpcm && !resampler && !envelope, "canceled pending source published DSP work");
            }
            const auto view = execute_service_task(service, rsp[arm], task);
            ++terminals;
            require(service.copy_pcm(view, std::span(pcm[arm]).first(frames * 2u)), "Free case owned PCM copy failed");
            require(service.release(view.token), "Free case PCM release failed");
            ++releases;
            std::int16_t l, r;
            require(!service.has_lease() && service.read_pcm(view, 0, l, r) == a::Error::stale_task,
                    "released Free case PCM was still readable");
        }
        require(owners[deferred] != owners[ordinary], "paired Free services shared a task owner");
        if (begin == free_at) require(pcm[deferred][1] > 0, "stolen tail became silent at Free");

        for (std::uint32_t frame = 0; frame < frames; ++frame) {
            const auto l = frame * 2, r = l + 1;
            if (begin == cleanup) {
                require(pcm[deferred][l] == 0 && pcm[deferred][r] == 0 && pcm[ordinary][l] == 0 && pcm[ordinary][r] == 0,
                        "cleaned up voices still produced PCM");
            } else if (begin >= old_stop) {
                require(pcm[deferred][l] == pcm[ordinary][l], "Free or stale pending pan altered the unaffected left PCM");
            }
            if (begin >= old_stop && end <= reclaim)
                require(pcm[deferred][r] == 0, "canceled delayed Start was audible before physical reuse");
            if (begin >= free_at && begin < cleanup)
                require(pcm[ordinary][r] >= 0, "canceled ordinary Start replaced the positive right source");
        }
        if (begin < cleanup) {
            const auto l = (frames - 1) * 2, r = l + 1;
            require(pcm[deferred][l] > 0 && pcm[ordinary][l] > 0 && pcm[ordinary][r] > 0,
                    "positive neighbor or ordinary right control was not audible");
            if (begin < free_at || begin >= reclaim)
                require(pcm[deferred][r] > 0, "old stolen tail or fresh delayed-arm reuse was not audible");
            if (end == before_reclaim) neighbor_before_gain = pcm[deferred][l];
            if (end == reclaim)
                require(pcm[deferred][l] < neighbor_before_gain, "neighbor gain did not affect its PCM at the canceled Start boundary");
        }
        begin = end;
    }
    require(services[deferred]->voices_retired() && services[ordinary]->voices_retired(), "Free case left voice obligations behind");
    std::cout << "actual_synth_deferred_free=passed tasks_per_arm=" << ends.size() << " max_frames_per_task=" << max_frames
              << " free=" << free_at << " last_unavailable=" << before_reclaim << " reusable=" << reclaim
              << " canceled_delayed_start=" << deferred_start + delay << " stale_delayed_pan=" << late_pan
              << " actual_terminals=" << terminals << " pcm_releases=" << releases << " original_parity=not_claimed\n";
    return EXIT_SUCCESS;
}

#endif

// Explicit private-ROM integration scenario, never a ROM-free CTest or game
// executable. Actual native Logo/Title/UI, canonical RSP/RDP, LUS OpenGL and
// checked SDL dummy PCM. Input is an explicitly owned software acquisition,
// NOT a fabricated physical/LUS connection. External scene requests end this
// scenario before gameplay; the game scene manager must perform that entry.
#include "scene_graphics.hpp"
#include "scene_storage.hpp"
#include "game_state.hpp"
#include "game_host.hpp"
#include "game_audio_driver.hpp"
#include "host_clock.hpp"
#include "application_manager.hpp"
#include "new_game_oak_driver.hpp"
#include "canonical_frame_capture.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {
namespace s = isle::startup;
namespace g = isle::game_host;
namespace h = isle::host;
namespace in = isle::game_input;
namespace ga = isle::game_audio;
void require(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
void checked(h::ClockError value) { require(value == h::ClockError::none,"GTL action/lease transition rejected"); }
void offer_ticks(h::GtlClock& clock, std::uint64_t ticks) {
    if (clock.stopping() || clock.stopped() || ticks == 0) return;
    // Source sends nonblocking to four entries; surplus is counted/dropped,
    // never replayed as catch-up GAME updates after a real GPU stall.
    const auto result = clock.offer_retraces(ticks);
    require(result == h::ClockError::none || result == h::ClockError::full,
            "source GTL retrace queue closed or exhausted");
}
struct SoftwareController {
    std::uint16_t buttons = 0;
    std::int8_t stick_x = 0, stick_y = 0;
    in::HostFrame sample() const noexcept {
        in::HostFrame frame{};
        frame[0] = {in::Connection::present,static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this)),0,buttons,stick_x,stick_y};
        return frame;
    }
};
void complete_read(in::Service& input, in::EventResult event, const SoftwareController& controller) {
    require(event.error == in::Error::none && bool(event.read),"explicit acquisition read request missing");
    const auto completed = input.complete_read(event.read,controller.sample());
    require(completed.error == in::Error::none,"actual owned software acquisition completion rejected");
}
enum class Scenario { roundtrip, full_title, reset_live_offsets, name_oak, audio_owner, audio_owner_stall_reset };
using Time = std::chrono::steady_clock;

struct PcmStall {
    static constexpr std::size_t prefix = 7;
    static constexpr std::uint64_t hold_vis = 3;
    std::array<std::int16_t, (isle::audio::AudioService::max_frames-prefix)*2> suffix;
    const std::int16_t* suffix_address = nullptr;
    std::size_t suffix_samples = 0;
    std::uint64_t prefix_vi = 0, release_vi = 0, prefix_offset = 0, withheld_offers = 0;
};

struct AudioObservation {
    ga::Output endpoint;
    ga::Session* session = nullptr;
    std::uint64_t frames = 0, non_silent_frames = 0, vi = 0, offers = 0, last_offer_epoch = 0;
    std::uint64_t releases = 0, endpoint_blocks = 0, old_voice_checks = 0, old_voice_epoch = 0;
    unsigned finishes = 0, polls = 0, inspections_until_loss = 0;
    bool silent_bootstrap = false, old_voices_retired = false, endpoint_lost = false;
    ga::Output::Acceptance last_submit, last_endpoint_submit;
    ga::Output::State last_poll = ga::Output::State::ready;
    std::optional<PcmStall> stall;
    const char* protocol_error = nullptr;

    explicit AudioObservation(ga::Output output) noexcept : endpoint(output) {}

    ga::Output::Acceptance forward(std::span<const std::int16_t> samples) noexcept {
        const auto accepted = last_endpoint_submit = endpoint.submit(endpoint.owner,samples);
        if (accepted.result == ga::Output::Submit::would_block) ++endpoint_blocks;
        if (!accepted.accepted_frames || accepted.accepted_frames > samples.size()/2) return accepted;
        std::uint32_t non_silent = 0;
        for (std::size_t n = 0; n < accepted.accepted_frames; ++n)
            if (samples[2*n] != 0 || samples[2*n+1] != 0) ++non_silent;
        if (!frames) silent_bootstrap = accepted.accepted_frames == 640 && !non_silent;
        frames += accepted.accepted_frames;
        non_silent_frames += non_silent;
        return accepted;
    }
    ga::Output::Acceptance offer(std::span<const std::int16_t> samples) noexcept {
        if (!stall) return forward(samples);
        auto& hold = *stall;
        const auto fail = [this](const char* reason) noexcept -> ga::Output::Acceptance {
            protocol_error = reason;
            return {};
        };
        if (hold.release_vi) {
            if (vi == hold.release_vi) return fail("PCM offered again before a fresh VI after suffix release");
            return forward(samples);
        }
        if (!hold.prefix_vi) {
            if (std::none_of(samples.begin(),samples.end(),[](auto x) { return x != 0; }))
                return forward(samples); // Select an actual nonzero Title mix lease, not silence.
            if (samples.size() <= 2*hold.prefix || samples.size()-2*hold.prefix > hold.suffix.size())
                return fail("selected cooked PCM cannot be split into seven frames and a bounded suffix");
            const auto offset = frames;
            const auto accepted = forward(samples.first(2*hold.prefix));
            if (accepted.result != ga::Output::Submit::accepted) return accepted;
            if (accepted.accepted_frames != hold.prefix) return fail("checked SDL did not accept exactly seven frames");
            const auto suffix = samples.subspan(2*hold.prefix);
            std::copy(suffix.begin(),suffix.end(),hold.suffix.begin());
            hold.suffix_address = suffix.data();
            hold.suffix_samples = suffix.size();
            hold.prefix_offset = offset;
            hold.prefix_vi = vi;
            return {ga::Output::Submit::would_block,accepted.accepted_frames};
        }
        if (samples.data() != hold.suffix_address || samples.size() != hold.suffix_samples ||
            !std::equal(samples.begin(),samples.end(),hold.suffix.begin()))
            return fail("retry did not offer the exact cooked PCM suffix at frame offset seven");
        if (vi-hold.prefix_vi <= hold.hold_vis) {
            ++hold.withheld_offers;
            return {ga::Output::Submit::would_block,0};
        }
        const auto accepted = forward(samples);
        if (accepted.result == ga::Output::Submit::accepted) {
            if (accepted.accepted_frames != samples.size()/2)
                return fail("checked SDL did not accept the complete retained suffix");
            hold.release_vi = vi;
            hold.suffix_address = nullptr;
        }
        return accepted;
    }

    ga::Output::Info inspect() noexcept {
        // Session::build inspects after the old PCM release, before deciding
        // whether to build another old task or acknowledge the graph reset.
        // Sampling here avoids reading "not retired" solely because PCM is leased.
        if (stall && stall->release_vi && !session->initialization_ready() && !session->service().has_lease()) {
            ++old_voice_checks;
            old_voice_epoch = session->source_frame_epoch();
            old_voices_retired = session->service().voices_retired();
        }
        auto info = endpoint.inspect(endpoint.owner);
        if (inspections_until_loss && --inspections_until_loss == 0) endpoint_lost = true;
        if (endpoint_lost) info.state = ga::Output::State::failed;
        return info;
    }

    ga::Output output() noexcept {
        return {this,+[](void* raw) noexcept {
            return static_cast<AudioObservation*>(raw)->inspect();
        },+[](void* raw,std::span<const std::int16_t> samples) noexcept {
            auto& self = *static_cast<AudioObservation*>(raw);
            ++self.offers;
            if (self.session) self.last_offer_epoch = self.session->source_frame_epoch();
            const auto accepted = self.last_submit = self.offer(samples);
            // Driver pump checks that Session released every fully accepted lease.
            if (accepted.result == ga::Output::Submit::accepted && accepted.accepted_frames == samples.size()/2)
                ++self.releases;
            return accepted;
        },+[](void* raw) noexcept {
            auto& self = *static_cast<AudioObservation*>(raw);
            ++self.finishes;
            return self.endpoint.finish(self.endpoint.owner);
        },+[](void* raw) noexcept {
            auto& self = *static_cast<AudioObservation*>(raw);
            ++self.polls;
            return self.last_poll = self.endpoint.poll(self.endpoint.owner);
        }};
    }
};

std::unique_ptr<g::Host> open_dummy_audio_host(const std::filesystem::path& host_data) {
    g::Config configuration;
    configuration.data_directory = host_data;
    configuration.input = g::InputMode::diagnostic_disabled;
    auto platform = g::Host::create(std::move(configuration));
    require(bool(platform),platform.message.data());
    const auto& info = platform.host->audio_info();
    require(info.physical_device == 0 && std::string_view(info.driver.data()) == "dummy",
            "actual SDL dummy endpoint did not use the default device policy");
    return std::move(platform.host);
}

template<class Exercise>
auto run_audio_owner_game(Exercise exercise) {
    std::packaged_task task(std::move(exercise));
    auto result = task.get_future();
    const auto deadline = Time::now()+std::chrono::seconds(30);
    std::thread game(std::move(task));
    // Main deliberately does not service any events, input, graphics or calls
    // until the actual SDL/RSP producer has retired.
    if (result.wait_until(deadline) != std::future_status::ready) {
        std::cerr << "private audio-owner: GAME did not retire without main platform service\n";
        std::_Exit(EXIT_FAILURE); // Cannot close the borrowed endpoint or wait forever on a stalled owner.
    }
    game.join();
    return result.get();
}

bool push_logical_removal(SDL_AudioDeviceID device) noexcept {
    SDL_Event removed{};
    removed.adevice.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    removed.adevice.which = device;
    return SDL_PushEvent(&removed);
}

SDL_malloc_func original_malloc = nullptr;
thread_local SDL_AudioDeviceID remove_on_queue_allocation = 0;
thread_local bool removal_posted = false;

// SDL 3.4.2 allocates an 8192-byte chunk for the first PCM put. On the
// submitting thread, post the real watched event but allow the copy to finish.
void* SDLCALL remove_during_queue_allocation(std::size_t bytes) {
    if (bytes == 8192 && remove_on_queue_allocation)
        removal_posted = push_logical_removal(std::exchange(remove_on_queue_allocation, 0));
    return original_malloc(bytes);
}

void install_audio_owner_allocator() {
    SDL_calloc_func calloc_fn;
    SDL_realloc_func realloc_fn;
    SDL_free_func free_fn;
    SDL_GetOriginalMemoryFunctions(&original_malloc, &calloc_fn, &realloc_fn, &free_fn);
    require(SDL_SetMemoryFunctions(remove_during_queue_allocation, calloc_fn, realloc_fn, free_fn),
            "install the audio-owner test's SDL allocation delegate");
}

enum class RemovalTiming { before_retrace, during_copy };

void exercise_audio_owner_loss(const isle::rom::Snapshot& snapshot, const std::filesystem::path& host_data,
                               RemovalTiming timing) {
    auto host = open_dummy_audio_host(host_data);
    const auto endpoint = host->audio_output();
    const auto logical_device = host->audio_info().logical_device;
    require(logical_device != 0,"dummy output did not expose the opened logical playback device");
    run_audio_owner_game([&snapshot,endpoint,logical_device,timing] {
        AudioObservation observed{endpoint};
        auto made = ga::Driver::create(snapshot,observed.output());
        require(bool(made),made.message.data());
        auto& audio = *made.driver;
        auto& session = audio.session();
        require(audio.pump() && session.service().has_lease(),
                "removal scenario did not retain completed bootstrap PCM");
        std::uint64_t expected_frames = 0;
        std::uint64_t expected_offers = 0;
        // Trigger the real watch on the software dummy endpoint, not a physical unplug.
        if (timing == RemovalTiming::during_copy) {
            require(audio.notify_retrace(1,0) && audio.pump() && !observed.offers &&
                    audio.notify_retrace(2,16666667),"bootstrap PCM did not reach its second notification");
            remove_on_queue_allocation = logical_device;
            const bool pumped = audio.pump();
            require(removal_posted,"the first SDL PCM queue copy did not see the removal event");
            require(observed.last_endpoint_submit.result == ga::Output::Submit::failed,
                    "Host reported a committed PCM copy as playable after the endpoint failed");
            require(!pumped && audio.error() == ga::DriverError::output,
                    "the terminal SDL playback failure did not fail GAME's submission");
            expected_frames = 640; // The real silent bootstrap block.
            expected_offers = 1;
            require(observed.silent_bootstrap && observed.frames == expected_frames && !session.native_ai_frames(),
                    "the failed copy lost acknowledged frames or credited them as playable");
        } else {
            require(push_logical_removal(logical_device),"SDL rejected the synthetic logical playback removal event");
            require(!audio.notify_retrace(1,0) && audio.error() == ga::DriverError::output,
                    "GAME did not observe the actual SDL endpoint loss as an output failure");
        }
        require(!audio.pump() && observed.offers == expected_offers && session.accepted_frames() == expected_frames &&
                session.service().has_lease(),"SDL endpoint loss retried or lost ownership of retained PCM");
        require(!audio.retire() && audio.error() == ga::DriverError::output && !observed.finishes && !observed.polls,
                "retirement replaced the endpoint failure or tried to drain the unavailable producer");
    });

    const auto first_error = host->error();
    const std::string first_message = host->message();
    require(!host->queue_present({}),"empty presentation unexpectedly succeeded after endpoint loss");
    require(first_error == g::Error::audio && first_message.find("was removed") != std::string::npos,
            "Host did not publish GAME's SDL removal before the unrelated invalid presentation");
    require(host->error() == first_error && host->message() == first_message,
            "invalid presentation replaced the first Host audio diagnostic");
    const auto closed = host->shutdown();
    require(closed.failed && closed.owners_released && closed.audio == isle::audio::SdlAudioOutput::CloseDisposition::aborted,
            "main did not abort and release the failed SDL endpoint after GAME retired and joined");
    require(host->error() == first_error && host->message() == first_message,
            "Host lost the first SDL audio diagnostic during shutdown");
}

int run_audio_owner(const isle::rom::Snapshot& snapshot, const std::filesystem::path& host_data) {
    auto host = open_dummy_audio_host(host_data);
    const auto endpoint = host->audio_output();
    const auto [accepted_frames,cue_frames] = run_audio_owner_game([&snapshot,endpoint] {
        {
            AudioObservation failed{endpoint};
            auto candidate = ga::Driver::create(snapshot,failed.output());
            require(bool(candidate),candidate.message.data());
            auto& driver = *candidate.driver;
            auto& session = driver.session();
            require(driver.pump() && session.service().has_lease(),
                    "actual failure scenario did not retain completed bootstrap PCM");
            require(!driver.notify_retrace(0,0) && driver.error() == ga::DriverError::execution,
                    "invalid retrace with healthy output was misreported as an endpoint failure");
            require(!driver.pump() && !failed.offers && !session.accepted_frames() &&
                    session.service().has_lease(),
                    "audio failure accepted or silently discarded the owned bootstrap PCM");
            require(!driver.retire() && driver.error() == ga::DriverError::execution && !failed.finishes && !failed.polls,
                    "audio retirement replaced the first failure or tried to drain the unavailable producer");
        }
        {
            AudioObservation failed{endpoint};
            auto candidate = ga::Driver::create(snapshot,failed.output());
            require(bool(candidate),candidate.message.data());
            auto& driver = *candidate.driver;
            // The endpoint passes pump admission, then fails before the Session builds.
            failed.inspections_until_loss = 2;
            require(!driver.pump() && driver.error() == ga::DriverError::output &&
                    !driver.session().service().has_lease() && !failed.offers,
                    "playback endpoint lost before task build was misreported or published PCM");
            require(!driver.retire() && !failed.finishes && !failed.polls,
                    "failed build tried to drain the unavailable producer");
        }
        AudioObservation observed{endpoint};
        auto made = ga::Driver::create(snapshot,observed.output());
        require(bool(made),made.message.data());
        auto& audio = *made.driver;
        auto& session = audio.session();
        require(audio.pump(),audio.message());
        require(session.source_frame_epoch() == 1 && session.service().has_lease() &&
                !session.accepted_frames() && !session.native_ai_frames() && !observed.frames,
                "real bootstrap did not retain its completed PCM before starting the clock");

        // The Title main cue is the only sound requested. Observe its actual
        // accepted PCM, without intercepting or replacing the SDL consumer.
        require(session.bgm_volume(0,0x7f00) == isle::audio::Error::none &&
                session.play_song(0,0x19) == isle::audio::Error::none,"Title song19 request failed");
        h::RetraceClock retraces(2250000,37609);
        const auto epoch = Time::now();
        const auto deadline = epoch+std::chrono::seconds(20);
        std::uint64_t ordinal = 0;
        const auto service = [&] {
            const auto now = Time::now();
            require(now < deadline,"actual GAME audio production/drain deadline expired");
            const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch).count());
            const auto ticks = retraces.advance(ns);
            for (std::uint64_t n = 0; n < ticks; ++n) require(audio.notify_retrace(++ordinal,ns),audio.message());
            require(audio.pump(),audio.message());
            if (ordinal < 2) require(!session.native_ai_frames() && !observed.frames,
                                     "bootstrap invented PCM or AI credit before two real notifications");
            if (!ticks) std::this_thread::sleep_until(std::min(deadline,now+std::chrono::milliseconds(1)));
        };
        while (observed.non_silent_frames < 1024) service();
        require(observed.silent_bootstrap,"first accepted PCM was not the silent 640-frame bootstrap");
        const auto cue_frames = observed.non_silent_frames;
        require(audio.stop(),audio.message());
        for (;;) {
            service();
            const auto drain = audio.poll_drain();
            require(drain != ga::Drain::failed,audio.message());
            if (drain == ga::Drain::drained) break;
        }
        const auto accepted_frames = session.accepted_frames();
        require(accepted_frames == observed.frames && accepted_frames >= 640+cue_frames &&
                session.state() == ga::Session::State::drained && !session.service().has_lease(),
                "actual GAME audio retirement lost PCM ownership or failed to drain");
        require(audio.retire(),audio.message());
        return std::pair{accepted_frames,cue_frames};
    });
    const auto closed = host->shutdown();
    require(!closed.failed && closed.owners_released && closed.audio == isle::audio::SdlAudioOutput::CloseDisposition::stream_drained,
            "main did not release the actual endpoint after GAME drain and join");
    exercise_audio_owner_loss(snapshot,host_data/"endpoint-loss",RemovalTiming::before_retrace);
    exercise_audio_owner_loss(snapshot,host_data/"endpoint-loss-after-copy",RemovalTiming::during_copy);
    std::cout << "native_audio_owner=passed cue=title_song_0x19 accepted_dummy_PCM_frames=" << accepted_frames
              << " cue_non_silent_frames_before_stop=" << cue_frames
              << " cold_bootstrap=actual_gated main_platform_calls_during_game=0"
                 " GAME_RSP=retired SDL=stream_drained_after_join physical_playback=not_claimed"
                 " synthetic_logical_removal=GAME_observed_Host_first_audio_fault_retained_after_close"
                 " removal_during_copy=640_frames_acknowledged_no_AI_credit_no_retry\n";
    return 0;
}
void exercise_audio_stall_reset(const isle::rom::Snapshot& snapshot, const std::filesystem::path& profile,
                                ga::Output endpoint, Time::time_point deadline) {
    AudioObservation observed{endpoint};
    auto made = ga::Driver::create(snapshot,observed.output());
    require(bool(made),made.message.data());
    auto& audio = *made.driver;
    auto& session = audio.session();
    observed.session = &session;
    auto& service = session.service();
    const auto* const ram = service.rdram_words().data();
    const auto catalog = isle::menu::hydrate(snapshot);
    require(bool(catalog),"complete private startup resource hydration rejected");

    std::uint64_t elapsed_vis = 0, skipped_vis = 0;
    std::uint64_t retirement_builds = 0, retirement_releases = 0, retirement_pcm_frames = 0;
    // Public VI-head observations, not direct reads of Session's private lag
    // register. Reset can resample the head independently of the previous build.
    std::uint32_t sampled_ai = 0, last_build_sample = 0, previous_build_sample = 0;
    const auto trace = [&](const char* event, std::uint64_t ns, std::uint64_t updates) {
        std::cout << "native_audio_stall event=" << event << " vi=" << observed.vi << " ns=" << ns
                  << " updates=" << updates << " service_epoch=" << session.source_frame_epoch()
                  << " ai_head=" << session.native_ai_frames() << " vi_sample=" << sampled_ai
                  << " build_vi_sample=" << last_build_sample << " prior_build_vi_sample=" << previous_build_sample
                  << " lease=" << service.has_lease()
                  << " accepted=" << observed.frames << " nonzero_accepted=" << observed.non_silent_frames
                  << " offers=" << observed.offers << " last_offer_epoch=" << observed.last_offer_epoch
                  << " elapsed_vis=" << elapsed_vis << " skipped_vis=" << skipped_vis
                  << " old_tasks=" << retirement_builds << " old_pcm_releases=" << retirement_releases
                  << " old_pcm_frames=" << retirement_pcm_frames
                  << " old_voice_unleased_checks=" << observed.old_voice_checks
                  << " old_voices_retired=" << observed.old_voices_retired
                  << " ready=" << session.initialization_ready()
                  << " finishes=" << observed.finishes << " polls=" << observed.polls;
        if (observed.stall) {
            const auto& hold = *observed.stall;
            std::cout << " block_stream_offset=" << hold.prefix_offset
                      << " suffix_frames=" << hold.suffix_samples/2 << " withheld_offers=" << hold.withheld_offers;
        }
        std::cout << '\n';
    };
    std::uint64_t ns = 0, paused_updates = 0, title_updates = 0, reset_vi = 0, tasks = 0;
    std::uint64_t fence_vi = 0, fence_elapsed = 0, fence_tasks = 0, fence_releases = 0, fence_frames = 0;
    std::uint64_t fence_offers = 0, fence_endpoint_blocks = 0, last_progress_vi = 0;
    bool stalled = false;
    const auto timeout = [&](const char* phase, const char* bound) {
        const auto submit_name = [](ga::Output::Submit result) {
            switch (result) {
            case ga::Output::Submit::accepted: return "accepted";
            case ga::Output::Submit::would_block: return "would_block";
            case ga::Output::Submit::failed: return "failed";
            }
            return "unknown";
        };
        const auto state_name = [](ga::Output::State state) {
            switch (state) {
            case ga::Output::State::ready: return "ready";
            case ga::Output::State::draining: return "draining";
            case ga::Output::State::drained: return "drained";
            case ga::Output::State::failed: return "failed";
            }
            return "unknown";
        };
        const auto& hold = observed.stall;
        std::cerr << "native_audio_stall event=timeout phase=\"" << phase << "\" bound=" << bound
                  << " ns=" << ns << " elapsed_vis=" << elapsed_vis << " skipped_vis=" << skipped_vis
                  << " notified_vis=" << observed.vi << " service_epoch=" << session.source_frame_epoch()
                  << " ready=" << session.initialization_ready() << " lease=" << service.has_lease()
                  << " ai_head=" << session.native_ai_frames() << " sound_frontier=" << service.synth().control_frontier().value
                  << " output=" << state_name(endpoint.inspect(endpoint.owner).state)
                  << " finishes=" << observed.finishes << " polls=" << observed.polls;
        if (hold) {
            std::cerr << " updates=" << paused_updates << " fence_elapsed_vis=" << elapsed_vis-fence_elapsed
                      << " fence_notified_vis=" << observed.vi-fence_vi << " last_progress_vi=" << last_progress_vi
                      << " prefix_vi=" << hold->prefix_vi << " suffix_release_vi=" << hold->release_vi
                      << " withheld_offers=" << hold->withheld_offers;
        }
        std::cerr << " new_tasks=" << tasks-fence_tasks << " pcm_releases=" << observed.releases-fence_releases
                  << " pcm_frames=" << observed.frames-fence_frames << " pcm_offers=" << observed.offers-fence_offers
                  << " last_offer_epoch=" << observed.last_offer_epoch
                  << " last_submit=" << (observed.offers ? submit_name(observed.last_submit.result) : "none")
                  << " last_submit_frames=" << observed.last_submit.accepted_frames
                  << " sdl_blocks=" << observed.endpoint_blocks-fence_endpoint_blocks
                  << " last_sdl_submit=" << (observed.frames || observed.endpoint_blocks
                        ? submit_name(observed.last_endpoint_submit.result) : "none")
                  << " last_sdl_frames=" << observed.last_endpoint_submit.accepted_frames
                  << " old_tasks=" << retirement_builds << " old_pcm_releases=" << retirement_releases
                  << " old_pcm_frames=" << retirement_pcm_frames
                  << " old_voices=" << (observed.old_voice_checks
                        ? (observed.old_voices_retired ? "retired" : "live") : "unobserved")
                  << " old_voice_unleased_checks=" << observed.old_voice_checks
                  << " old_voice_checked_epoch=" << observed.old_voice_epoch;
        // Stop clears the facade requests immediately; nonzero tempo reports a
        // retained CSP binding, not necessarily an active note. Only the
        // unleased voice observation above can distinguish physical retirement.
        for (unsigned p = 0; p < 2; ++p) {
            std::uint32_t tempo = 0;
            const auto query = session.get_bgm_tempo(p,tempo);
            std::cerr << " bgm" << p << "_requested=" << session.bgm_playing(p)
                      << " bgm" << p << "_tempo=" << tempo << " bgm" << p << "_query=" << static_cast<int>(query);
        }
        unsigned sound_requests = 0;
        for (unsigned slot = 0; slot < ga::sound_slots; ++slot)
            if (session.playing_sound(slot) >= 0) ++sound_requests;
        std::cerr << " sfx_requests=" << sound_requests << '\n';
        throw std::runtime_error(phase);
    };
    const auto pump = [&](bool fresh_vi) {
        const auto before_epoch = session.source_frame_epoch();
        const auto before_head = session.native_ai_frames();
        const auto before_ready = session.initialization_ready();
        const auto before_lease = service.has_lease();
        auto* hold = observed.stall ? &*observed.stall : nullptr;
        const auto before_prefix = hold ? hold->prefix_vi : 0;
        const auto before_release = hold ? hold->release_vi : 0;
        const auto before_retries = hold ? hold->withheld_offers : 0;
        const auto before_frames = observed.frames;
        const auto before_releases = observed.releases;
        if (stalled && fresh_vi && !before_release) trace("notify",ns,paused_updates);
        const bool ok = audio.pump();
        require(!observed.protocol_error,observed.protocol_error);
        require(ok,audio.message());
        require(observed.frames == session.accepted_frames(),"Driver/SDL accepted-frame ledgers disagreed");
        if (observed.vi < 2)
            require(!observed.frames && !session.native_ai_frames(),"bootstrap invented PCM/AI credit before two real VIs");
        const auto epoch = session.source_frame_epoch();
        if (epoch != before_epoch) {
            ++tasks; // A successful Driver pump executed and completed the published task.
            if (stalled && before_prefix && !session.initialization_ready()) ++retirement_builds;
            previous_build_sample = last_build_sample;
            last_build_sample = sampled_ai;
        }
        if (!hold || !hold->prefix_vi) return;
        if (stalled && before_release && !before_ready) {
            retirement_releases += observed.releases-before_releases;
            retirement_pcm_frames += observed.frames-before_frames;
        }

        require(service.rdram_words().data() == ram,"reset recycled the actual borrowed audio RAM");
        if (!hold->release_vi) {
            require(before_lease && service.has_lease() && epoch == before_epoch &&
                    observed.frames == hold->prefix_offset+hold->prefix && session.native_ai_frames() == before_head &&
                    observed.finishes == 0,"partial PCM credited AI, dropped its lease, built or finished");
            if (!before_prefix) {
                require(before_ready && hold->withheld_offers > before_retries,
                        "prefix lacked a ready Session or same-pump suffix retry");
                trace("prefix",ns,paused_updates);
                require(session.restart() == isle::audio::Error::none && !session.initialization_ready() &&
                        service.has_lease() && session.source_frame_epoch() == epoch,
                        "asynchronous restart did not stay busy behind the retained suffix");
                trace("restart_requested",ns,paused_updates);
            } else {
                require(!session.initialization_ready(),"restart became ready with retained PCM");
                if (fresh_vi && observed.vi-hold->prefix_vi <= hold->hold_vis) {
                    require(hold->withheld_offers-before_retries >= 2,
                            "both Driver submit attempts did not retry the exact suffix on a held VI");
                    trace("suffix_withheld",ns,paused_updates);
                }
            }
        } else if (!before_release) {
            require(observed.vi-hold->prefix_vi > hold->hold_vis &&
                    observed.frames == hold->prefix_offset+hold->prefix+hold->suffix_samples/2 &&
                    !session.initialization_ready() && epoch != before_epoch && service.has_lease(),
                    "exact suffix release did not hand off once to an actual client retirement build");
            trace("suffix_accepted",ns,paused_updates);
        }
        if (!before_ready && session.initialization_ready()) {
            require(stalled && hold->release_vi && retirement_builds && retirement_releases == retirement_builds &&
                    observed.old_voice_checks && observed.old_voices_retired && epoch != before_epoch && service.has_lease() &&
                    observed.last_offer_epoch != epoch && !observed.finishes,
                    "restart did not reach a new ready build after actual old voices and PCM retired");
            for (unsigned p = 0; p < 2; ++p) {
                std::uint32_t tempo = 0;
                require(!session.bgm_playing(p) && session.get_bgm_tempo(p,tempo) == isle::audio::Error::none && !tempo,
                        "freshly registered CSP retained an old sequence binding");
            }
            reset_vi = observed.vi;
            trace("reset_ready",ns,paused_updates);
        } else if (stalled && epoch != before_epoch && before_release &&
                   (retirement_builds <= 4 || retirement_builds % 16 == 0)) {
            trace("build",ns,paused_updates);
        }
    };

    h::RetraceClock retraces(2250000,37609);
    Time::time_point epoch;
    constexpr auto phase_vis = 120u;
    const auto advance = [&](std::optional<std::uint64_t> limit, const char* phase, auto on_vi) {
        const auto now = Time::now();
        ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch).count());
        const auto ticks = retraces.advance(ns);
        elapsed_vis += ticks;
        // A catch-up batch at one clock sample cannot witness independent
        // held-suffix VIs or advance the old synth graph by that many blocks.
        const auto notifications = stalled && ticks ? 1u : ticks;
        skipped_vis += ticks-notifications;
        if (now >= deadline) timeout(phase,"wall_deadline");
        if (limit && elapsed_vis > *limit) timeout(phase,"elapsed_vi_budget");
        for (std::uint64_t n = 0; n < notifications; ++n) {
            require(audio.notify_retrace(++observed.vi,ns),audio.message());
            sampled_ai = session.native_ai_frames();
            on_vi();
            pump(true);
        }
        if (!notifications) pump(false);
        return ticks;
    };
    const auto idle = [] {};
    const auto raw_time = [&] { return static_cast<std::uint32_t>(h::RetraceClock::guest_ticks(ns)); };
    pump(false);
    require(session.source_frame_epoch() == 1 && service.has_lease() && !observed.offers,
            "actual bootstrap did not retain completed PCM before the clock started");
    {
        SoftwareController controller;
        in::Service input;
        require(input.start(controller.sample()) == in::Error::none,"owned software input initialization failed");
        isle::game::State state(profile);
        isle::scene::Storage storage;
        h::GtlClock clock({1,phase_vis,2,true,0});
        auto application = isle::application::Manager::create(snapshot,state,input,session,clock,*catalog.catalog);
        require(bool(application),application.message.data());
        auto& manager = *application.manager;
        require(manager.resume() == ISLE_GAME_OK,manager.message());
        const auto* boot = manager.pending_entry();
        require(boot && boot->operation == ISLE_APPLICATION_ENTRY_BOOT,"actual Manager did not request Boot first");
        auto entry = manager.borrow_entry(boot->serial);
        require(bool(entry),"could not borrow the actual Boot entry");

        std::unique_ptr<s::Runtime> runtime;
        auto renderer = isle::scene::graphics::Frame::create(*catalog.catalog,snapshot,{true,{12000000,4*1024*1024}});
        require(bool(renderer),renderer.message.data());
        auto& graphics = *renderer.frame;
        auto started = s::Runtime::create_boot(*catalog.catalog,input,session,state,storage,raw_time());
        require(bool(started),started.message.data());
        runtime = std::move(started.runtime);
        const auto read_input = [&] { complete_read(input,input.retrace(),controller); };
        const auto update = [&] {
            const auto publication = input.update();
            require(publication.error == in::Error::none && publication.accepted &&
                    publication.acknowledged == publication.accepted,"Source update lacked an actual input publication");
            const auto step = runtime->tick(raw_time());
            require(step != s::Step::failed,runtime->message());
            checked(clock.finish_update());
            return step;
        };
        const auto stop_clock = [&] {
            clock.request_stop();
            require(clock.poll().kind == h::ActionKind::stopped,"Source retained a live GTL context at retirement");
        };
        // Cold Vulkan/Source admission is outside the live VI schedule.
        epoch = Time::now();
        for (;;) {
            offer_ticks(clock,advance(phase_vis,"Boot exceeded 120 actual VIs",read_input));
            const auto action = clock.poll();
            if (action.kind == h::ActionKind::update && update() == s::Step::boot_complete) break;
            require(action.kind == h::ActionKind::wait || action.kind == h::ActionKind::update,
                    "unexpected GTL action before Boot retirement");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(runtime->updates() > 0 && runtime->save_initialization() && *runtime->save_initialization(),
                "Boot returned without actual updates and profile initialization");
        stop_clock();
        require(runtime->retire(),runtime->message());
        runtime.reset();
        const auto boot_serial = entry.intent().serial;
        entry = {};
        require(manager.complete_entry(boot_serial,0) == ISLE_GAME_OK,manager.message());
        checked(clock.reset({}));
        require(manager.resume() == ISLE_GAME_OK,manager.message());
        const auto* title = manager.pending_entry();
        require(title && title->operation == ISLE_APPLICATION_ENTRY_TITLE && title->argument == 8,
                "actual Manager did not dispatch Title(8) after Boot");
        entry = manager.borrow_entry(title->serial);
        require(bool(entry),"could not borrow the actual Title entry");
        auto titled = s::Runtime::create_title(*catalog.catalog,input,session,state,storage,raw_time());
        require(bool(titled),titled.message.data());
        runtime = std::move(titled.runtime);

        const auto next_title_update = [&](std::uint64_t limit, const char* budget) {
            std::uint64_t ticks = 0;
            while (!(ticks = advance(limit,budget,read_input)))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            offer_ticks(clock,ticks);
            const auto action = clock.poll();
            require(action.kind != h::ActionKind::draw,"GTL requested an unplanned Title draw instead of an update");
            require(action.kind != h::ActionKind::wait,"GTL was still waiting after a fresh Title VI");
            require(action.kind == h::ActionKind::update,"GTL paused or stopped instead of admitting a Title update");
            const auto step = update();
            require(step != s::Step::scene_exit,"Title Source requested an unexpected scene exit");
            require(step == s::Step::updated,"Title Source returned a non-Title update status");
        };

        const auto cue_start_frames = observed.non_silent_frames;
        next_title_update(elapsed_vis+phase_vis,"Title draw admission exceeded 120 actual VIs");
        const auto title_view = runtime->view();
        require(title_view.title && title_view.title->active(),"first Title update did not enter the movie");
        const auto draw = clock.poll();
        require(draw.kind == h::ActionKind::draw,"first Title update did not produce a GTL draw");
        const auto draw_update = runtime->updates();
        trace("title_draw_begin",ns,draw_update);
        require(graphics.begin(title_view,{draw.token.context}),graphics.message());
        checked(clock.accept_draw(draw.token));

        // The real first draw can spend seconds in cold software Vulkan, with
        // Source mutation forbidden until its fence. Keep servicing real
        // elapsed audio VIs, but bound this graphics phase by wall time, not by
        // the number of VIs available for Title source and cue progress.
        for (;;) {
            const auto result = graphics.poll();
            require(result != isle::scene::graphics::Poll::failed,graphics.message());
            advance(std::nullopt,"Title canonical Frame exceeded the wall deadline",read_input);
            if (result == isle::scene::graphics::Poll::completed) {
                const auto frame = graphics.completed();
                require(graphics.quiescent() && frame && frame.gpu_token && frame.rgba.size() == 320u*240u*4u,
                        "Title did not return its actual canonical Frame fence");
                break;
            }
            require(result == isle::scene::graphics::Poll::pending,"Title draw lost its in-flight canonical Frame");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto terminal = clock.offer_terminal(draw.token,h::Terminal::completed);
        require(terminal != h::ClockError::duplicate,"Title GTL draw terminal was already offered");
        require(terminal == h::ClockError::none,"Title GTL rejected the completed Frame token");
        trace("title_draw_completed",ns,runtime->updates());

        // The original Manager writes (1,1) on Title entry, overriding any
        // draw interval set before resume. The first post-fence update then
        // schedules another Draw, so the next poll is not an update. Keep the
        // real first draw; now put the next draw beyond the cue's 120 updates
        // and the one resumed update, without discarding any draw action.
        checked(clock.set_intervals(1,phase_vis+3));

        const auto cue_limit = elapsed_vis+phase_vis;
        const char* cue_wait = "Title cue budget expired before the first post-fence update";
        for (;;) {
            next_title_update(cue_limit,cue_wait);
            if (runtime->updates() == draw_update+1) trace("title_post_fence_update",ns,runtime->updates());
            const auto view = runtime->view();
            require(view.title && view.title->active(),"Title movie ended before its cue witness");
            // Title requests 0x19 itself. A request, live CSP binding and
            // nonzero cooked mix are separate witnesses, not soloed BGM.
            std::uint32_t tempo = 0;
            require(session.get_bgm_tempo(0,tempo) == isle::audio::Error::none,"Title main CSP tempo query failed");
            if (!session.bgm_playing(0)) cue_wait = "Title cue budget expired without a main BGM request";
            else if (!tempo) cue_wait = "Title cue budget expired without a bound main CSP sequence";
            else if (observed.non_silent_frames-cue_start_frames < 1024)
                cue_wait = "Title cue budget expired without 1024 accepted nonzero PCM frames";
            else break;
        }

        // tick/finish_update and the real draw have both returned. No Source
        // tick or GTL offer while real elapsed VIs continue on the audio owner.
        paused_updates = runtime->updates();
        const auto gtl = clock.stats();
        require(paused_updates > 0 && observed.silent_bootstrap && graphics.quiescent() &&
                !clock.buffered_retraces(),"could not establish a clean returned Source fence");
        // Do not wait out the first full cue to make its old graph cheaper to
        // retire. Both Title CSPs and its ambient request belong to that cue.
        std::uint32_t aux_tempo = 0;
        unsigned ambient_slot = ga::sound_slots;
        for (unsigned slot = 0; slot < ga::sound_slots; ++slot)
            if (session.playing_sound(slot) == 0x2c) ambient_slot = slot;
        const auto ambient_request = session.sound_request_serial(ambient_slot);
        require(session.bgm_playing(1) && session.get_bgm_tempo(1,aux_tempo) == isle::audio::Error::none &&
                aux_tempo && ambient_request,"first live Title mix lacked its auxiliary CSP or ambient request");
        checked(clock.request_pause());
        require(clock.poll().kind == h::ActionKind::paused,"GTL did not pause at the returned Source fence");
        fence_vi = last_progress_vi = observed.vi;
        fence_elapsed = elapsed_vis;
        fence_tasks = tasks;
        fence_releases = observed.releases;
        fence_frames = observed.frames;
        fence_offers = observed.offers;
        fence_endpoint_blocks = observed.endpoint_blocks;
        const auto& hold = observed.stall.emplace();
        stalled = true;
        trace("fence",ns,paused_updates);
        const auto stall_phase = [&] {
            if (!hold.prefix_vi) return "waiting for first nonzero Title PCM lease";
            if (observed.vi-hold.prefix_vi <= hold.hold_vis) return "holding exact PCM suffix";
            if (!hold.release_vi) return "waiting for SDL to accept exact suffix";
            return "retiring old Title graph";
        };
        // The admitted Title ambient sound 0x2c has a two-second release at
        // pitch 1. Bound it in generated frames, not variable AI task quotas.
        // Allow one task each for the stop callback, final release block, and
        // Session retirement after accepting that block.
        constexpr auto retirement_frame_budget =
            2u * ga::source_rate + 3u * isle::audio::AudioService::max_frames;
        while (!reset_vi) {
            const auto prefix_vi = hold.prefix_vi;
            const auto release_vi = hold.release_vi;
            const auto old_pcm = retirement_releases;
            advance(std::nullopt,stall_phase(),idle);
            require(clock.paused() && runtime->updates() == paused_updates && clock.stats().retraces == gtl.retraces &&
                    clock.stats().updates == gtl.updates && !clock.buffered_retraces(),
                    "audio-side progress consumed a gameplay update or offered a GTL retrace while fenced");
            // Only real PCM advances the old graph; count idle notifications
            // separately so an output or scheduling stall cannot spin forever.
            if (hold.prefix_vi != prefix_vi || hold.release_vi != release_vi || retirement_releases != old_pcm)
                last_progress_vi = observed.vi;
            if (reset_vi) break;
            if (retirement_pcm_frames >= retirement_frame_budget)
                timeout(stall_phase(),"old_retirement_pcm_frame_budget");
            if (observed.vi-last_progress_vi >= phase_vis)
                timeout(stall_phase(),"120_independent_vis_without_phase_progress");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        require(hold.release_vi >= hold.prefix_vi+hold.hold_vis+1 &&
                hold.withheld_offers >= 1+2*hold.hold_vis && observed.frames > fence_frames,
                "three-notification suffix hold or independent SDL progress was not witnessed");
        constexpr auto looping_sfx = 14; // Indefinitely looped SFX, unrelated to Title.
        int replacement_slot = -1;
        require(!session.sound_request_serial(ambient_slot) &&
                session.play_sound(looping_sfx,{},replacement_slot) == isle::audio::Error::none &&
                replacement_slot == static_cast<int>(ambient_slot),
                "fresh audio did not reuse the original Title ambient GAME slot");
        const auto replacement_request = session.sound_request_serial(ambient_slot);
        require(replacement_request && replacement_request != ambient_request,
                "reused GAME slot retained the old Title request identity");
        const auto replacement_intact = [&] {
            return session.playing_sound(ambient_slot) == looping_sfx &&
                session.sound_request_serial(ambient_slot) == replacement_request;
        };
        const auto replacement_start_frames = observed.non_silent_frames;
        checked(clock.resume());
        require(clock.poll().kind == h::ActionKind::wait && runtime->updates() == paused_updates,
                "Source resumed from a stale GTL offer");
        stalled = false;
        const auto ready_vi = observed.vi;
        next_title_update(elapsed_vis+phase_vis,"resume exceeded 120 actual VIs");
        require(observed.vi > ready_vi && runtime->updates() == paused_updates+1 &&
                clock.stats().updates == gtl.updates+1,"Source did not resume exactly once on a fresh actual VI");
        require(clock.poll().kind == h::ActionKind::wait,"GTL scheduled unplanned work after the resumed Title update");
        trace("resumed",ns,runtime->updates());
        // Keep the same Title alive, with real updates but no additional draw.
        checked(clock.set_intervals(1,900));
        const auto binding_limit = elapsed_vis+phase_vis;
        while (observed.non_silent_frames-replacement_start_frames < 1024)
            next_title_update(binding_limit,"replacement did not produce nonzero checked dummy PCM");
        require(!session.bgm_playing(0) && !session.bgm_playing(1) && replacement_intact(),
                "post-reset audio did not isolate the replacement SFX");
        for (unsigned slot = 0; slot < ga::sound_slots; ++slot)
            if (slot != ambient_slot)
                require(!session.sound_request_serial(slot),"another SFX obscured the replacement binding witness");

        // Thunder at 750, 792 and 840 is independently observable via three
        // distinct requests. The third comes from the same real Title case
        // as rain Stop; neither host VIs nor animation time count that case.
        unsigned thunder_requests = 0;
        std::uint64_t last_thunder = 0;
        const auto late_cue_limit = elapsed_vis+900;
        while (thunder_requests < 3) {
            next_title_update(late_cue_limit,"Title did not reach its third thunder cue");
            auto newest = last_thunder;
            for (unsigned slot = 0; slot < ga::sound_slots; ++slot)
                if (session.playing_sound(slot) == 0x18)
                    newest = std::max(newest,session.sound_request_serial(slot));
            if (newest != last_thunder) {
                ++thunder_requests;
                last_thunder = newest;
            }
            require(replacement_intact(),thunder_requests == 3
                    ? "Title's delayed ambient Stop retired the exact-slot replacement at the third thunder"
                    : "exact-slot replacement did not survive until Title's third thunder");
            const auto view = runtime->view();
            require(view.title && view.title->active(),"Title movie ended before the delayed ambient Stop boundary");
        }
        next_title_update(late_cue_limit,"Title did not advance past the delayed ambient Stop boundary");
        require(replacement_intact(),"exact-slot replacement was lost after the delayed ambient Stop boundary");
        title_updates = runtime->updates();
        trace("ambient_stop_boundary_passed",ns,title_updates);
        stop_clock();
        require(clock.drawn_frames() == 1 && clock.stats().submissions == 1 && clock.stats().terminals == 1,
                "Title GTL admission did not retire exactly one actual draw");
        require(graphics.retire(),graphics.message());
        require(runtime->retire(),runtime->message());
        runtime.reset();
        entry = {};
        require(manager.retire() == ISLE_GAME_OK,manager.message());
        const auto stopped = input.stop();
        require(stopped.error == in::Error::none && !input.running() &&
                std::none_of(stopped.cancelled.begin(),stopped.cancelled.end(),[](const auto& token) { return bool(token); }),
                "input retired with an outstanding Source publication");
    }

    require(audio.stop(),audio.message());
    const auto drain_limit = elapsed_vis+phase_vis;
    for (;;) {
        advance(drain_limit,"stream drain exceeded 120 actual VIs",idle);
        const auto drained = audio.poll_drain();
        require(drained != ga::Drain::failed,audio.message());
        if (drained == ga::Drain::drained) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(session.state() == ga::Session::State::drained && !service.has_lease() && service.voices_retired() &&
            observed.finishes == 1 && observed.polls && observed.last_poll == ga::Output::State::drained,
            "actual final finish/poll left a stream, PCM or client owner live");
    trace("drained",ns,title_updates);
    require(audio.retire(),audio.message());
}

int run_audio_owner_stall_reset(const isle::rom::Snapshot& snapshot, const std::filesystem::path& root,
                                Time::time_point deadline) {
    auto host = open_dummy_audio_host(root/"host");
    const auto endpoint = host->audio_output();
    // Reserve time to report the worker's wall timeout before the join watchdog.
    std::packaged_task<void()> exercise([&] {
        exercise_audio_stall_reset(snapshot,root/"profile",endpoint,deadline-std::chrono::milliseconds(250));
    });
    auto result = exercise.get_future();
    std::thread game(std::move(exercise));
    if (result.wait_until(deadline) != std::future_status::ready) {
        std::cerr << "private audio-owner-stall-reset: GAME did not return within deadline\n";
        std::_Exit(EXIT_FAILURE); // Main cannot close the checked SDL stream while GAME borrows it.
    }
    game.join();
    result.get();
    const auto closed = host->shutdown();
    require(!closed.failed && closed.owners_released && closed.audio == isle::audio::SdlAudioOutput::CloseDisposition::stream_drained,
            "main did not close the real SDL stream after GAME Driver retirement and join");
    std::cout << "native_audio_owner_stall_reset=passed startup_runtime=actual title_mix=nonzero_checked_dummy_PCM"
                 " prefix_frames=7 withheld_VIs=3 exact_slot_reuse=survived_Title_ambient_stop"
                 " SDL=stream_drained_after_join"
                 " raw_payload=none Original_and_physical_playback=not_claimed\n";
    return 0;
}

void create_existing_profile(const std::filesystem::path& path) {
    auto fixture = isle::save::GameSession::open(path,0x13579u);
    require(bool(fixture),"real preexisting profile fixture could not acquire its Store");
    require(!fixture.session.set_player_flag(16,true) && !fixture.session.set_screen_offsets(8,-6),
            "real preexisting profile fixture mutation failed");
    const auto committed = fixture.session.commit(0x13579u);
    require(committed.outcome == isle::save::CommitOutcome::published && committed.generation == 1 &&
            committed.durability != isle::save::Durability::none && !committed.error && !committed.cleanup_error,
            "preexisting profile fixture lacks an actual acknowledged durable commit");
}
void check_existing_profile(const std::filesystem::path& path) {
    // Called only after run's application State/Store lock has actually retired.
    auto cold = isle::save::GameSession::open(path,0);
    require(bool(cold) && cold.state == isle::save::GameLoadState::ready,"cold existing profile was not retained");
    const auto data = cold.session.snapshot();
    require(bool(data),"cold profile snapshot unavailable");
    const auto flag = data.value.player_flag(16);
    const auto screen = data.value.screen_offsets();
    require(flag && flag.value && screen && screen.value.horizontal == 8 && screen.value.vertical == -6 &&
            data.value.generation() == 1,"RAM-only new-game reset implicitly committed over the existing disk profile");
}
int run(const std::filesystem::path& rom, const std::filesystem::path& root, Scenario scenario) {
    const auto stall_deadline = Time::now()+std::chrono::seconds(55);
    const bool full_title = scenario == Scenario::full_title;
    const bool reset_offsets = scenario == Scenario::reset_live_offsets || scenario == Scenario::name_oak;
    const bool name_oak = scenario == Scenario::name_oak;
    for (const auto* name : {"SDL_AUDIO_DRIVER","SDL_AUDIODRIVER"}) {
        const char* value = std::getenv(name);
        require(value && std::string_view(value) == "dummy","private integration requires explicit SDL dummy audio; no physical driver selection");
    }
    require(root.is_absolute() && std::filesystem::is_directory(root) && !std::filesystem::is_symlink(root),
            "private integration needs an existing absolute nonsymlink owned root");
    if (scenario == Scenario::audio_owner_stall_reset)
        require(std::filesystem::is_empty(root),"private audio stall/reset requires a fresh empty owned root");
    require(std::filesystem::create_directory(root/"profile") && std::filesystem::create_directory(root/"host") &&
            std::filesystem::create_directory(root/"proof"),"private scenario child roots must be newly owned, never reused");
    if (reset_offsets) create_existing_profile(root/"profile");
    const auto snapshot = isle::rom::read_snapshot(rom);
    if (scenario == Scenario::audio_owner) return run_audio_owner(snapshot,root/"host");
    if (scenario == Scenario::audio_owner_stall_reset) return run_audio_owner_stall_reset(snapshot,root,stall_deadline);
    auto catalog = isle::menu::hydrate(snapshot);
    require(bool(catalog),"complete private startup resource hydration rejected");
    // A valid owned persisted config deliberately disagrees with this adapter's
    // required backend. ConsoleVariable's reload must not erase the override.
    {
        std::ofstream config(root/"host"/"35mmIsle.json");
        config << "{\"Window\":{\"Backend\":{\"Id\":123456},\"Width\":640,\"Height\":480}}\n";
        require(bool(config),"owned renderer-precedence configuration write failed");
    }
    g::Config configuration;
    configuration.data_directory = root/"host";
    configuration.input = g::InputMode::diagnostic_disabled;
    auto platform = g::Host::create(std::move(configuration));
    require(bool(platform),platform.message.data());
    auto& host = *platform.host;
    auto audio_owner = isle::game_audio::Driver::create(snapshot,host.audio_output());
    require(bool(audio_owner),audio_owner.message.data());
    auto& audio = *audio_owner.driver;
    require(SDL_GL_GetCurrentContext() != nullptr,"actual required OpenGL override was lost during CVar reload");
    const auto disabled = host.acquire_input();
    require(disabled.completed && disabled.controller_bits == 0 &&
        std::all_of(disabled.ports.begin(),disabled.ports.end(),[](const auto& p) {
            return p.connection == in::Connection::absent && p.identity == 0;
        }),"diagnostic-disabled input invented physical controller metadata");
    SoftwareController controller;
    in::Service input;
    require(input.start(controller.sample()) == in::Error::none,"owned software input initialization failed");
    isle::game::State game_state(root/"profile");
    isle::scene::Storage scene_storage;
    h::GtlClock clock({1,1,2,true,0});
    auto application = isle::application::Manager::create(snapshot,game_state,input,audio.session(),clock,*catalog.catalog);
    require(bool(application),application.message.data());
    auto& manager = *application.manager;
    require(&manager.screen_offsets() == &game_state.screen_offsets(),
            "Manager must expose the actual stable State-owned four-endpoint VI record");
    require(manager.resume()==ISLE_GAME_OK,manager.message());
    const auto* initial_entry=manager.pending_entry();
    require(initial_entry&&initial_entry->operation==ISLE_APPLICATION_ENTRY_BOOT,
        "original application manager did not request Boot first");
    auto entry_borrow=manager.borrow_entry(initial_entry->serial);
    require(bool(entry_borrow),"actual application Boot entry borrow failed");
    // Reverse destruction order is essential on every thrown failure: actual
    // graphics drain/join, then callbacks/native objects, then GAME audio/SDL.
    std::unique_ptr<s::Runtime> runtime;
    auto renderer = isle::scene::graphics::Frame::create(*catalog.catalog,snapshot,{true,{12000000,4*1024*1024}});
    require(bool(renderer),renderer.message.data());
    auto& graphics = *renderer.frame;
    auto started = s::Runtime::create_boot(*catalog.catalog,input,audio.session(),game_state,scene_storage,0);
    require(bool(started),started.message.data());
    runtime = std::move(started.runtime);
    require(runtime->save_initialization() == nullptr,"save initialization ran before the actual first logo wait");
    h::RetraceClock retraces(2250000,37609);
    const auto epoch = std::chrono::steady_clock::now();
    const auto deadline = epoch+std::chrono::seconds(1800);
    std::uint64_t ordinal = 0, canonical_frames = 0, presentations = 0, first_menu_update = 0;
    std::uint64_t busy_audio_begin = 0, greatest_busy_audio_progress = 0;
    std::optional<h::FrameToken> executing;
    bool saw_title = false, saw_main_music = false, saw_aux_music = false, menu_capture = false;
    bool saw_save_after_wait = false, saw_logo = false, saw_menu = false, queued_menu_ready = false;
    bool logo_capture = false, title_capture = false;
    bool queued_logo_ready = false, queued_title_ready = false;
    bool calibration_exercised = false;
    bool hold_prompt_present = false, refused_prompt_queue = false, resumed_prompt_present = false;
    unsigned prompt_presses = 0, prompt_releases = 0;
    std::uint64_t prompt_hold_start = 0;
    constexpr std::uint16_t confirm_button = 0x8000;
    std::uint8_t last_logo_rgb = 255;
    unsigned fade_changes = 0, stage = 0;
    std::uint64_t stable_since = 0;
    const auto set_pad = [&](std::uint16_t buttons,std::int8_t x=0,std::int8_t y=0) {
        controller.buttons=buttons; controller.stick_x=x; controller.stick_y=y;
        stable_since=runtime->updates();
    };
    const auto expect_live = [&](int horizontal,int vertical) {
        const auto& live = manager.screen_offsets();
        require(&live == &game_state.screen_offsets() && live.horizontal_start == horizontal &&
                live.horizontal_end == horizontal && live.vertical_start == vertical && live.vertical_end == vertical,
                "actual Source VI service did not publish all four endpoints into canonical State");
        if (runtime) {
            const auto view = runtime->view();
            require(view.screen_offsets.horizontal == horizontal && view.screen_offsets.vertical == vertical,
                    "Startup render projection did not use canonical live VI");
        }
    };
    const auto expect_saved_calibration = [&] {
        const auto saved = game_state.save()->snapshot();
        require(bool(saved),"calibration source settings snapshot unavailable");
        const auto screen = saved.value.screen_offsets();
        require(screen && screen.value.horizontal == 8 && screen.value.vertical == -6 &&
                saved.value.generation() == 1,
                "live calibration mutated saved settings before actual options exit");
    };
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        require(now < deadline,"actual startup integration wall deadline expired; no completion claimed");
        require(host.pump_events(),host.message());
        const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch).count());
        const auto ticks = retraces.advance(ns);
        for (std::uint64_t n = 0; n < ticks; ++n) {
            complete_read(input,input.retrace(),controller);
            require(audio.notify_retrace(++ordinal,ns),audio.message());
        }
        offer_ticks(clock,ticks);
        require(audio.pump(),audio.message());
        saw_main_music |= audio.session().bgm_playing(0);
        saw_aux_music |= audio.session().bgm_playing(1);
        if (executing) {
            const auto result = graphics.poll();
            require(result != isle::scene::graphics::Poll::failed,graphics.message());
            if (result == isle::scene::graphics::Poll::completed) {
                require(!graphics.busy() && graphics.quiescent(),"completed graphics retained actual RAM/native/GPU borrowers");
                greatest_busy_audio_progress = std::max(greatest_busy_audio_progress,audio.session().accepted_frames()-busy_audio_begin);
                checked(clock.offer_terminal(*executing,h::Terminal::completed));
                executing.reset();
                const auto frame = graphics.completed();
                require(frame && frame.rgba.size() == 320u*240u*4u,"actual framebuffer readback has wrong complete extent");
                if (!host.presentation_pending()) {
                    const auto* ui = runtime->menu_ui();
                    queued_menu_ready = ui && ui->source_state() == 3 && runtime->updates()-stable_since >= 30;
                    queued_logo_ready = runtime->phase() == s::Phase::logo &&
                        runtime->logo_counter() >= 10 && runtime->logo_counter() < 60;
                    const auto prepared_view = runtime->view();
                    queued_title_ready = prepared_view.title && prepared_view.title->active() &&
                        prepared_view.title->source_time() >= 50;
                    if(!logo_capture && queued_logo_ready)
                        isle::private_capture::write_frame(root/"proof"/"canonical-logo-frame.ppm",frame.rgba);
                    if(!title_capture && queued_title_ready)
                        isle::private_capture::write_frame(root/"proof"/"canonical-title-frame.ppm",frame.rgba);
                    if(!menu_capture && queued_menu_ready)
                        isle::private_capture::write_frame(root/"proof"/"canonical-menu-frame.ppm",frame.rgba);
                    require(host.queue_present(frame.rgba,frame.screen_offsets),host.message());
                    if (scenario == Scenario::roundtrip && stage == 2 && ui &&
                        ui->source_state() == 2 && runtime->updates()-stable_since >= 30) {
                        // Keep a real prompt surface queued, but let Source and the next readback advance.
                        hold_prompt_present = true;
                        prompt_hold_start = runtime->updates();
                        controller.buttons = confirm_button;
                        stage = 3;
                    }
                } else if (hold_prompt_present && !refused_prompt_queue) {
                    require(!host.queue_present(frame.rgba,frame.screen_offsets) &&
                            host.presentation_pending() && host.error() == g::Error::none,
                            "occupied Host must refuse the new surface and retain its pending presentation");
                    refused_prompt_queue = true;
                }
                ++canonical_frames;
            }
        }
        if (hold_prompt_present) {
            require(runtime->updates()-prompt_hold_start < 90,
                    "prompt press/release or occupied Host refusal failed to complete");
            if (refused_prompt_queue && stage == 4 && prompt_releases != 0) {
                require(prompt_presses == 1 && prompt_releases == 1,
                        "lost or duplicate A edge while a prior presentation was pending");
                hold_prompt_present = false;
            }
        }
        if (host.presentation_pending() && !hold_prompt_present) {
            const auto shown = host.try_present();
            require(shown != g::Present::failed,host.message());
            if (shown == g::Present::completed) {
                ++presentations;
                resumed_prompt_present |= refused_prompt_queue;
                // This tag belongs to the retained copied presentation, not
                // whatever native UI state has advanced to during a decline.
                if (!logo_capture && queued_logo_ready) {
                    logo_capture = true;
                    std::cout<<"startup_surface_ready stage=logo"<<std::endl;
                }
                if (!title_capture && queued_title_ready) {
                    title_capture = true;
                    std::cout<<"startup_surface_ready stage=title"<<std::endl;
                }
                if (!menu_capture && queued_menu_ready) {
                    menu_capture = true;
                    std::cout<<"startup_surface_ready stage=menu"<<std::endl;
                }
            }
        }
        if (!executing) {
            const auto action = clock.poll();
            if (action.kind == h::ActionKind::update) {
                require(graphics.quiescent(),"native tick attempted before actual graphics retirement");
                const auto publication = input.update();
                require(publication.error == in::Error::none && publication.accepted &&
                        publication.acknowledged == publication.accepted,"contUpdate did not receive a real publication acknowledgement");
                if (hold_prompt_present) {
                    const auto port = input.snapshot().primary();
                    prompt_presses += (port.pressed & confirm_button) != 0;
                    prompt_releases += (port.released & confirm_button) != 0;
                }
                const auto step = runtime->tick(static_cast<std::uint32_t>(h::RetraceClock::guest_ticks(ns)));
                require(step != s::Step::failed,runtime->message());
                const auto view = runtime->view();
                if (runtime->phase() == s::Phase::logo) {
                    saw_logo = true;
                    if (runtime->updates() == 1) require(runtime->save_initialization() == nullptr,"save initialization preceded first source wait");
                    if (runtime->updates() == 2) {
                        require(runtime->save_initialization() && *runtime->save_initialization(),"source logo did not initialize save after its first wait");
                        saw_save_after_wait = true;
                        expect_live(0,0);
                    }
                    IsleSprite* sprite = nullptr;
                    require(isle_game_sprite_view(view.game,view.logo_sprite,&sprite) == ISLE_GAME_OK,"live logo sprite state missing");
                    require(sprite->red == sprite->green && sprite->green == sprite->blue,"actual source logo RGB fade diverged between channels");
                    if (sprite->red != last_logo_rgb) {
                        require(runtime->logo_counter() >= 60,"actual logo faded before its concurrent minimum hold");
                        ++fade_changes; last_logo_rgb = sprite->red;
                    }
                }
                checked(clock.finish_update());
                if (step == s::Step::boot_complete) {
                    require(saw_save_after_wait && runtime->controller() == 0 && fade_changes == 20 && last_logo_rgb == 0,
                            "complete source logo/controller/save/20-step RGB transition was not observed");
                    clock.request_stop(); clock.poll();
                    require(clock.stopped(),"old logo GTL epoch did not actually quiesce");
                    require(runtime->retire(),runtime->message());
                    runtime.reset();
                    const auto boot_serial=entry_borrow.intent().serial;
                    const auto boot_argument=entry_borrow.intent().argument;
                    const isle::application::EntryBorrow empty_entry;
                    require(manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,boot_argument),
                        "actual Boot borrow did not authorize its pending entry");
                    require(!manager.owns_entry(empty_entry,ISLE_APPLICATION_ENTRY_BOOT,boot_argument) &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_TITLE,boot_argument) &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,boot_argument^1u),
                        "default/wrong-operation/wrong-argument borrow authorized the real Boot entry");
                    auto moved_boot=std::move(entry_borrow);
                    require(!entry_borrow &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,boot_argument) &&
                            manager.owns_entry(moved_boot,ISLE_APPLICATION_ENTRY_BOOT,boot_argument),
                        "Boot capability did not transfer exclusively to its moved-to borrower");
                    entry_borrow=std::move(moved_boot);
                    require(!moved_boot &&
                            !manager.owns_entry(moved_boot,ISLE_APPLICATION_ENTRY_BOOT,boot_argument) &&
                            manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,boot_argument),
                        "restored Boot capability left a moved-from authorization");
                    entry_borrow={};
                    require(!entry_borrow &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,boot_argument),
                        "released Boot borrow retained entry authorization");
                    const auto boot_completion=manager.complete_entry(boot_serial,0);
                    require(boot_completion==ISLE_GAME_OK,manager.message());
                    checked(clock.reset({1,1,2,true,0}));
                    const auto printer_capability=input.require(in::Operation::printer);
                    require(printer_capability==in::Error::unsupported,
                        "actual input unexpectedly advertised a native printer endpoint");
                    require(manager.resume()==ISLE_GAME_OK,manager.message());
                    const auto* title_entry=manager.pending_entry();
                    require(title_entry&&title_entry->operation==ISLE_APPLICATION_ENTRY_TITLE&&title_entry->argument==8 &&
                            title_entry->serial==boot_serial+1,
                        "original application manager did not select immediate real Title(8) after Boot");
                    const auto title_serial=title_entry->serial;
                    require(!manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_TITLE,8),
                        "released Boot borrower authorized the next Title entry");
                    entry_borrow=manager.borrow_entry(title_serial);
                    require(bool(entry_borrow) &&
                            manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_TITLE,8),
                        "actual Title entry lifetime borrow did not authorize its pending entry");
                    require(!manager.owns_entry(empty_entry,ISLE_APPLICATION_ENTRY_TITLE,8) &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_BOOT,8) &&
                            !manager.owns_entry(entry_borrow,ISLE_APPLICATION_ENTRY_TITLE,9),
                        "default/wrong-operation/wrong-argument borrow authorized the real Title entry");
                    require(manager.error()==ISLE_GAME_OK,manager.message());
                    const auto printer_diagnostic_generation=manager.resources().overlay_generation(
                        ISLE_APPLICATION_OVERLAY_UNK_SEGMENT_AA18E0);
                    require(printer_diagnostic_generation==0,
                        "printer-absent Boot-to-Title route loaded the printer Diagnostic overlay");
                    // Public owner observations only: no independently sampled
                    // GAME printer-test return and no Diagnostic entry/completion.
                    std::cout<<"startup_printer_absence input_printer=unsupported boot_completed=1 boot_borrow_released=1"
                        <<" boot_serial="<<boot_serial<<" title_serial="<<title_serial
                        <<" title_argument=8 consecutive_entry=1 manager_error=OK printer_diagnostic_overlay_generation="
                        <<printer_diagnostic_generation
                        <<" live_capability=actual_boot_and_title default_rejected=1 moved_from_rejected=1"
                        <<" released_rejected=1 wrong_operation_rejected=1 wrong_argument_rejected=1"<<std::endl;
                    expect_live(reset_offsets?8:0,reset_offsets?-6:0);
                    auto title=s::Runtime::create_title(*catalog.catalog,input,audio.session(),game_state,scene_storage,
                        static_cast<std::uint32_t>(h::RetraceClock::guest_ticks(ns)));
                    require(bool(title),title.message.data());
                    runtime=std::move(title.runtime);
                    first_menu_update=runtime->updates();
                    saw_menu=true;
                    continue;
                } else if (step == s::Step::scene_exit) {
                    require(stage == (reset_offsets?17u:9u) &&
                            runtime->exit().scene == isle::menu::scene::SourceScene::beach &&
                            runtime->exit().entry_flags == 1,
                            "actual menu did not produce source result0/new-game notice1 after confirmation");
                    if (reset_offsets) {
                        const auto data = game_state.save()->snapshot();
                        require(bool(data),"reset source snapshot missing");
                        const auto screen = data.value.screen_offsets();
                        const auto flag = data.value.player_flag(16);
                        require(screen && screen.value.horizontal == 0 && screen.value.vertical == 0 &&
                                flag && !flag.value && data.value.generation() == 1,
                                "new-game confirmation failed to reset RAM while preserving durable generation");
                    }
                    clock.request_stop(); clock.poll();
                    require(clock.stopped(),"menu GTL exit retained a context");
                    break;
                }
                const auto* ui = runtime->menu_ui();
                auto* title = view.title;
                if (title) saw_title |= title->active();
                if (ui) {
                    if (reset_offsets && !(stage >= 100 && stage <= 115))
                        require(ui->screen_offsets().horizontal == 8 && ui->screen_offsets().vertical == -6,
                                "RAM-only new-game reset incorrectly changed live VI offsets during the source exit wait");
                    const auto state = ui->source_state();
                    if (stage == 0 && saw_title) {
                        if (!full_title && title->active() && title->source_time() >= 100) { controller.buttons = 0x1000; stage = 1; }
                        else if (full_title && state == 2 && !title->active()) { stage = 2; stable_since = runtime->updates(); }
                    } else if (stage == 1 && state == 2 && !title->active()) { controller.buttons = 0; stage = 2; stable_since = runtime->updates(); }
                    else if (stage == 2 && scenario != Scenario::roundtrip && runtime->updates()-stable_since >= 30) {
                        controller.buttons = confirm_button; stage = 3;
                    }
                    else if (stage == 3 && state == 3) { controller.buttons = 0; stage = 4; stable_since = runtime->updates(); }
                    else if (stage == 4 && runtime->updates()-stable_since >= 30) { controller.buttons = 0x4000; stage = 5; }
                    else if (stage == 5 && state == 2) { controller.buttons = 0; stage = 6; stable_since = runtime->updates(); }
                    else if (stage == 6 && runtime->updates()-stable_since >= 30) { controller.buttons = 0x1000; stage = 7; }
                    else if (stage == 7 && state == 3) { controller.buttons = 0; stage = 8; stable_since = runtime->updates(); }
                    else if (stage == 8 && runtime->updates()-stable_since >= 30 && menu_capture) {
                        if (scenario == Scenario::reset_live_offsets && !calibration_exercised) {
                            set_pad(0,0,-80); stage=100; // Continue -> Options.
                        } else
                        if (reset_offsets) { set_pad(0,0,80); stage=10; }
                        else { controller.buttons=0x8000; stage=9; }
                    } else if (stage==10 && runtime->updates()-stable_since>=4) { set_pad(0); stage=11; }
                    else if (stage==11 && runtime->updates()-stable_since>=30) { set_pad(0x8000); stage=12; }
                    else if (stage==12 && runtime->updates()-stable_since>=4) { set_pad(0); stage=13; }
                    else if (stage==13 && runtime->updates()-stable_since>=60) { set_pad(0,-80,0); stage=14; }
                    else if (stage==14 && runtime->updates()-stable_since>=4) { set_pad(0); stage=15; }
                    else if (stage==15 && runtime->updates()-stable_since>=30) { set_pad(0x8000); stage=16; }
                    else if (stage==16 && runtime->updates()-stable_since>=4) { set_pad(0); stage=17; }
                    else if (stage==100 && runtime->updates()-stable_since>=4) { set_pad(0); stage=101; }
                    else if (stage==101 && runtime->updates()-stable_since>=30) { set_pad(0x8000); stage=102; }
                    else if (stage==102 && state==8) { set_pad(0); stage=103; }
                    else if (stage==103 && runtime->updates()-stable_since>=80) { set_pad(0x8000); stage=104; }
                    else if (stage==104 && runtime->updates()-stable_since>=4) { set_pad(0); stage=105; }
                    else if (stage==105 && runtime->updates()-stable_since>=30) { set_pad(0,-80); stage=106; }
                    else if (stage==106 && runtime->updates()-stable_since>=4) { set_pad(0); stage=107; }
                    else if (stage==107 && runtime->updates()-stable_since>=4) {
                        expect_live(7,-6); expect_saved_calibration(); set_pad(0x4000); stage=108;
                    } else if (stage==108 && runtime->updates()-stable_since>=4) { set_pad(0); stage=109; }
                    else if (stage==109 && runtime->updates()-stable_since>=40) {
                        expect_live(8,-6); expect_saved_calibration(); set_pad(0x8000); stage=110;
                    } else if (stage==110 && runtime->updates()-stable_since>=4) { set_pad(0); stage=111; }
                    else if (stage==111 && runtime->updates()-stable_since>=30) { set_pad(0x1000); stage=112; }
                    else if (stage==112 && runtime->updates()-stable_since>=4) { set_pad(0); stage=113; }
                    else if (stage==113 && runtime->updates()-stable_since>=4) {
                        expect_live(0,0); expect_saved_calibration(); set_pad(0x4000); stage=114;
                    } else if (stage==114 && runtime->updates()-stable_since>=4) { set_pad(0); stage=115; }
                    else if (stage==115 && runtime->updates()-stable_since>=40) {
                        expect_live(8,-6); expect_saved_calibration(); set_pad(0x4000); stage=116;
                    } else if (stage==116 && runtime->updates()-stable_since>=4) { set_pad(0); stage=117; }
                    else if (stage==117 && state==2) {
                        expect_live(8,-6); calibration_exercised=true; set_pad(0); stage=6;
                    }
                }
            } else if (action.kind == h::ActionKind::draw) {
                require(graphics.begin(runtime->view(),{static_cast<unsigned>(canonical_frames&1)}),graphics.message());
                checked(clock.accept_draw(action.token));
                executing = action.token;
                busy_audio_begin = audio.session().accepted_frames();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(saw_logo && saw_menu && saw_title && logo_capture && title_capture && menu_capture &&
            saw_main_music && greatest_busy_audio_progress != 0,
            "real startup, visible logo/title/menu or independent audio-during-GPU behavior was not exercised");
    if (full_title) require(saw_aux_music,"natural title did not actually start the auxiliary music context");
    if (scenario == Scenario::roundtrip)
        require(refused_prompt_queue && resumed_prompt_present && prompt_presses == 1 && prompt_releases == 1,
                "actual Host queue refusal, single A edge and resumed presentation were not observed");
    if (scenario == Scenario::reset_live_offsets)
        require(calibration_exercised,"actual calibration preview/B-cancel/Start reset source path was not exercised");
    require(graphics.quiescent(),graphics.message());
    std::uint64_t reentry_frames = 0;
    isle::private_scene::NameOakMetrics scene_metrics;
    if (name_oak) {
        const auto title_result=static_cast<std::int32_t>(runtime->exit().scene);
        require(runtime->retire(),runtime->message());
        runtime.reset();
        require(host.cancel_present(),host.message());
        const auto title_serial=entry_borrow.intent().serial;
        entry_borrow={};
        require(manager.complete_entry(title_serial,title_result)==ISLE_GAME_OK,manager.message());
        checked(clock.reset({1,1,2,true,0}));
        require(manager.resume()==ISLE_GAME_OK,manager.message());
        clock.request_stop();clock.poll();
        require(clock.stopped(),"source manager handoff retained a Name clock context");
        scene_metrics = isle::private_scene::exercise_name_to_oak(snapshot,game_state,scene_storage,
            input,host,audio,graphics,clock,retraces,ordinal,epoch,deadline,root,manager);
    } else {
    auto* const persistent_save = game_state.save();
    auto* const initialization_evidence = game_state.save_initialization();
    auto* const native_backing = scene_storage.game();
    require(persistent_save && initialization_evidence && game_state.scene_notices() == 1,
            "actual source new-game notice/profile was not retained at the manager boundary");
    require(!persistent_save->set_player_flag(12,true),"source-owned reentry profile mutation failed");
    auto old_runtime = std::move(runtime);
    require(old_runtime->retire(),old_runtime->message());
    const auto reentry_ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-epoch).count());
    auto reentered = s::Runtime::create_title(*catalog.catalog,input,audio.session(),game_state,scene_storage,
        static_cast<std::uint32_t>(h::RetraceClock::guest_ticks(reentry_ns)));
    require(bool(reentered),reentered.message.data());
    runtime = std::move(reentered.runtime);
    require(scene_storage.game() == native_backing && runtime->phase() == s::Phase::title_menu &&
            runtime->logo_counter() == 0 && game_state.save() == persistent_save &&
            game_state.save_initialization() == initialization_evidence,
            "title reentry replayed boot, changed backing or replaced the persistent profile owner");
    if (reset_offsets) expect_live(8,-6);
    // The retired old wrapper must not destroy new content in borrowed Storage.
    old_runtime.reset();
    auto boot_again = s::Runtime::create_boot(*catalog.catalog,input,audio.session(),game_state,scene_storage,0);
    require(!boot_again && scene_storage.game() == native_backing,
            "second boot reused an initialized profile or destroyed the live reentered native scene");
    controller.buttons = 0;
    require(host.cancel_present(),host.message());
    checked(clock.reset({1,1,2,true,0}));
    unsigned prompt_presentations = 0;
    bool queued_prompt = false;
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        require(now < deadline,"actual persistent-state title reentry deadline expired");
        require(host.pump_events(),host.message());
        const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch).count());
        const auto ticks = retraces.advance(ns);
        for (std::uint64_t n=0;n<ticks;++n) {
            complete_read(input,input.retrace(),controller);
            require(audio.notify_retrace(++ordinal,ns),audio.message());
        }
        offer_ticks(clock,ticks);
        require(audio.pump(),audio.message());
        if (executing) {
            const auto result = graphics.poll();
            require(result != isle::scene::graphics::Poll::failed,graphics.message());
            if (result == isle::scene::graphics::Poll::completed) {
                require(graphics.quiescent(),"reentry graphics retained native/readback borrowers");
                checked(clock.offer_terminal(*executing,h::Terminal::completed));
                executing.reset();
                const auto frame = graphics.completed();
                if (!host.presentation_pending()) {
                    queued_prompt = runtime->menu_ui() && runtime->menu_ui()->source_state() == 2;
                    if(queued_prompt && prompt_presentations==9)
                        isle::private_capture::write_frame(root/"proof"/"canonical-reentered-title-frame.ppm",frame.rgba);
                    require(host.queue_present(frame.rgba,frame.screen_offsets),host.message());
                }
                ++reentry_frames;
            }
        }
        if (host.presentation_pending()) {
            const auto shown = host.try_present();
            require(shown != g::Present::failed,host.message());
            if (shown == g::Present::completed && queued_prompt && prompt_presentations < 10) {
                if (++prompt_presentations == 10)
                    std::cout<<"startup_surface_ready stage=reentered_title"<<std::endl;
            }
        }
        if (prompt_presentations == 10) clock.request_stop();
        if (!executing) {
            const auto action = clock.poll();
            if (action.kind == h::ActionKind::stopped) break;
            if (action.kind == h::ActionKind::update) {
                const auto publication = input.update();
                require(publication.error == in::Error::none && publication.accepted &&
                        publication.acknowledged == publication.accepted,"reentry contUpdate lacked actual publication");
                require(runtime->tick(static_cast<std::uint32_t>(h::RetraceClock::guest_ticks(ns))) == s::Step::updated,
                        runtime->message());
                require(runtime->logo_counter() == 0 && !runtime->view().title->active(),
                        "source title-only reentry unexpectedly replayed logo/movie");
                checked(clock.finish_update());
            } else if (action.kind == h::ActionKind::draw) {
                require(graphics.begin(runtime->view(),{static_cast<unsigned>(reentry_frames&1)}),graphics.message());
                checked(clock.accept_draw(action.token));
                executing = action.token;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto reentry_snapshot = persistent_save->snapshot();
    require(reentry_snapshot && reentry_snapshot.value.player_flag(12).value &&
            game_state.save() == persistent_save && game_state.scene_notices() == 1,
            "source reentry lost profile mutation/lock ownership or consumed Oak's notice");
    }
    require(graphics.quiescent() && graphics.retire(),graphics.message());
    if (runtime) {
        require(runtime->retire(),runtime->message());
        runtime.reset();
    }
    entry_borrow={};
    require(manager.cancel()==ISLE_GAME_OK&&manager.retire()==ISLE_GAME_OK,manager.message());
    const auto stopped_input = input.stop();
    require(stopped_input.error == in::Error::none && !input.running() &&
            std::none_of(stopped_input.cancelled.begin(),stopped_input.cancelled.end(),[](const auto& token) { return bool(token); }),
            "actual input shutdown retained an unacknowledged publication");
    require(host.cancel_present(),host.message());
    require(audio.stop(),audio.message());
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        require(now < deadline,"actual SDL/native audio retirement deadline expired");
        require(host.pump_events(),host.message());
        const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch).count());
        const auto ticks = retraces.advance(ns);
        for (std::uint64_t n = 0; n < ticks; ++n) require(audio.notify_retrace(++ordinal,ns),audio.message());
        require(audio.pump(),audio.message());
        const auto drain = audio.poll_drain();
        require(drain != isle::game_audio::Drain::failed,audio.message());
        if (drain == isle::game_audio::Drain::drained) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto accepted_frames = audio.session().accepted_frames();
    require(audio.retire(),audio.message());
    const auto closed = host.shutdown();
    require(!closed.failed && closed.owners_released && closed.audio == isle::audio::SdlAudioOutput::CloseDisposition::stream_drained,
            "actual platform/audio/GUI/worker ownership did not retire after observed stream drain");
    std::cout << "native_startup_runtime=passed title_mode=" << (full_title?"natural_end":"actual_Start_interrupt")
              << " canonical_frames=" << canonical_frames << " real_LUS_presentations=" << presentations
              << " persistent_profile_title_reentry=" << (name_oak?"not_requested":"passed")
              << " reentry_canonical_frames=" << reentry_frames
              << " name_to_Oak_source_dispatch=" << (name_oak?"passed":"not_requested")
              << " name_canonical_frames=" << scene_metrics.name_frames
              << " name_LUS_presentations=" << scene_metrics.name_presentations
              << " Oak_canonical_frames=" << scene_metrics.oak_frames
              << " Oak_LUS_presentations=" << scene_metrics.oak_presentations
              << " Oak_confirmed_course_request=" << (name_oak?"0_not_yet_gameplay":"not_requested")
              << " live_VI_reset_scenario=" << (reset_offsets?"passed":"not_requested")
              << " accepted_dummy_PCM_frames=" << accepted_frames << " max_audio_frames_during_GPU_wait=" << greatest_busy_audio_progress
              << " menu_first_update=" << first_menu_update << " gtl_queue_dropped_retraces=" << clock.stats().dropped_retraces
              << " logo_RGB_changes=20 menu=A_to_main_B_to_prompt_Start_to_main new_game_source_scene=0 entry_flags=1"
                 " canonical_RGBA_capture=private_PPM_NOT_window external_window_visual_inspection=required input=explicit_owned_software_NOT_LUS_or_physical"
                 " audio=actual_RSP_checked_SDL_dummy_drained gameplay_Original_numerical_hardware_parity=not_claimed\n";
    return 0;
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
#else
int main(int argc,char** argv) {
#endif
    try {
        require(argc == 4,"expected PRIVATE_ROM NEW_EXISTING_OWNED_ROOT MODE(roundtrip|full-title|reset-live-offsets|name-oak|audio-owner|audio-owner-stall-reset)");
        const auto mode = std::filesystem::path(argv[3]).u8string();
        require(mode == u8"roundtrip" || mode == u8"full-title" || mode == u8"reset-live-offsets" || mode == u8"name-oak" ||
                mode == u8"audio-owner" || mode == u8"audio-owner-stall-reset",
                "unknown source startup scenario");
        const auto scenario = mode == u8"full-title"?Scenario::full_title:
                              mode == u8"reset-live-offsets"?Scenario::reset_live_offsets:
                              mode == u8"name-oak"?Scenario::name_oak:
                              mode == u8"audio-owner"?Scenario::audio_owner:
                              mode == u8"audio-owner-stall-reset"?Scenario::audio_owner_stall_reset:Scenario::roundtrip;
        const std::filesystem::path root(argv[2]);
        if (scenario == Scenario::audio_owner) install_audio_owner_allocator();
        const auto status = run(std::filesystem::path(argv[1]),root,scenario);
        if (scenario == Scenario::reset_live_offsets) check_existing_profile(root/"profile");
        return status;
    } catch (const std::exception& e) { std::cerr << "private actual startup integration: " << e.what() << '\n'; return 1; }
}

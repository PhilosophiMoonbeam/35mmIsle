#include "35mmisle/audio_transport.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <iostream>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __linux__
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
using Output = isle::audio::SdlAudioOutput;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
// The pinned SDL 3.4.2 stream queue allocates 8192-byte chunks for small puts.
constexpr std::size_t sdl_queue_chunk_bytes = 8192;
SDL_malloc_func original_malloc = nullptr;
thread_local int queue_allocations_until_failure = 0;

void* SDLCALL fail_queue_allocation(std::size_t bytes) {
    if (bytes == sdl_queue_chunk_bytes && queue_allocations_until_failure > 0 &&
        --queue_allocations_until_failure == 0) {
        return nullptr;
    }
    return original_malloc(bytes);
}

void install_dummy_allocator() {
    // This standalone executable installs the delegate before SDL initialization.
    // It injects a one-shot failure only on the submitting thread, not the mixer.
    SDL_calloc_func calloc_fn;
    SDL_realloc_func realloc_fn;
    SDL_free_func free_fn;
    SDL_GetOriginalMemoryFunctions(&original_malloc, &calloc_fn, &realloc_fn, &free_fn);
    require(SDL_SetMemoryFunctions(fail_queue_allocation, calloc_fn, realloc_fn, free_fn),
            "install the dummy test's SDL allocation delegate");
}

void opened(Output& output, Output::Config config = {32006, 256, 0}) {
    if (!output.open(config)) {
        throw std::runtime_error(std::string(output.error().operation.data()) + ": " + output.error().message.data());
    }
    require(output.info().logical_device != 0 &&
            !SDL_IsAudioDevicePhysical(output.info().logical_device), "open must return a real logical SDL handle");
}
template<class Predicate>
void until(Predicate predicate, const char* message) {
    const Uint64 deadline = SDL_GetTicks() + 5000;
    do {
        SDL_PumpEvents();
        if (predicate()) return;
        SDL_Delay(2);
    } while (SDL_GetTicks() < deadline);
    throw std::runtime_error(message);
}
bool named(SDL_AudioDeviceID device, std::string_view expected) {
    const char* name = SDL_GetAudioDeviceName(device);
    return name && expected == name;
}
SDL_AudioDeviceID first_playback(bool multiple) {
    int count = 0;
    SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
    const SDL_AudioDeviceID first = devices && count > 0 ? devices[0] : 0;
    SDL_free(devices);
    require(first != 0 && (!multiple || count >= 2), "test requires enumerated playback endpoints");
    return first;
}
void submit_and_consume(Output& output) {
    std::array<std::int16_t, 512> pcm{};
    for (std::size_t i = 0; i < pcm.size(); ++i) pcm[i] = (i % 32 < 16) ? 1000 : -1000;
    require(output.pause(), "pause actual logical consumer");
    require(output.try_submit(pcm) == Output::Submit::accepted, "consumer accepts a complete bounded PCM block");
    const auto queued = output.query();
    require(queued && queued.paused && queued.queued_source_frames == 256 && queued.available_output_bytes > 0,
            "paused consumer retains source frames with output ready to consume");
    require(output.try_submit(pcm) == Output::Submit::would_block, "full queue with consumable output must backpressure");
    require(SDL_AudioDevicePaused(output.info().logical_device), "backpressure must not release a manual pause");
    require(output.resume(), "resume actual logical consumer");
    // Flush is intentionally deferred: SDL resampling can retain a short tail.
}
void finish(Output& output, std::uint64_t accepted) {
    require(output.finish_input() && output.finish_input(), "flush is idempotent");
    until([&] {
        const auto drain = output.poll_drain();
        require(drain != Output::Drain::error, "actual SDL stream reported a drain error");
        return drain == Output::Drain::stream_drained;
    }, "actual SDL stream did not drain within five seconds");
    const auto drained = output.query();
    require(drained && drained.queued_source_frames == 0 && drained.available_output_bytes == 0 &&
            drained.accepted_source_frames == accepted, "real consumer drains the exact accepted-frame count");
    const auto closed = output.close();
    require(!closed.failed && closed.disposition == Output::CloseDisposition::stream_drained, "observed stream drain closes without abort");
    require(output.close().disposition == closed.disposition, "close is idempotent");
    require((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) != 0, "transport closes only its own SDL audio reference");
}
void require_priming(Output& output, std::size_t frames) {
    const auto queue = output.query();
    require(queue && queue.paused && SDL_AudioDevicePaused(output.info().logical_device) &&
            queue.accepted_source_frames == frames && queue.queued_source_frames == frames,
            "startup pause retains every accepted whole source frame");
}

// Observe the actual dummy consumer after conversion, without reading from or
// competing with the bound SDL stream. Nonzero stereo frames must arrive in
// order, once each; the rest of the device buffer may be silence.
struct Postmix {
    std::atomic<std::size_t> frames{0};
    std::atomic<bool> mismatch{false};
    static void SDLCALL observe(void* userdata, const SDL_AudioSpec* spec, float* data, int bytes) {
        auto& self = *static_cast<Postmix*>(userdata);
        if (spec->channels != 2 || spec->format != SDL_AUDIO_F32) {
            self.mismatch.store(true);
            return;
        }
        auto frames = self.frames.load();
        for (int i = 0; i < bytes / static_cast<int>(sizeof(float)); i += 2) {
            if (data[i] == 0.0f && data[i + 1] == 0.0f) continue;
            constexpr std::array<float, 4> expected{0.125f, 0.25f, 0.375f, 0.5f};
            if (frames >= expected.size() || data[i] != expected[frames] || data[i + 1] != -expected[frames]) {
                self.mismatch.store(true);
            }
            ++frames;
        }
        self.frames.store(frames);
    }
};

void dummy_priming(int device_rate) {
    Postmix postmix;
    Output output;
    constexpr std::size_t bound = 16384;
    constexpr int source_rate = 32006;
    const std::array<std::int16_t, 2> frame{4096, -4096};
    opened(output, {source_rate, bound, 0, true});
    require_priming(output, 0);
    const auto& info = output.info();
    const auto nominal = (std::uint64_t{static_cast<unsigned>(info.device_buffer_frames)} * source_rate +
                          info.device.freq - 1) / info.device.freq;
    const auto target = nominal + (source_rate == info.stream_output.freq ? 0 : 7);
    require(nominal > 2 && target <= bound, "dummy callback period must fit the preroll regression");
    const std::vector<std::int16_t> leading(static_cast<std::size_t>(target - 2) * 2, 2048);
    require(output.try_submit(leading) == Output::Submit::accepted, "accept block below preroll target");
    require_priming(output, static_cast<std::size_t>(target - 2));
    require(output.try_submit(frame) == Output::Submit::accepted, "accept penultimate preroll frame");
    require_priming(output, static_cast<std::size_t>(target - 1));
    require(output.try_submit(frame) == Output::Submit::accepted, "accept final preroll frame");
    require(!output.query().paused && !SDL_AudioDevicePaused(info.logical_device),
            "reaching one converted callback period releases the startup pause");
    finish(output, target);

    opened(output, {source_rate, bound, 0, true});
    require(output.try_submit(frame) == Output::Submit::accepted, "accept short finite tail");
    require_priming(output, 1);
    require(output.finish_input() && !SDL_AudioDevicePaused(output.info().logical_device),
            "finish starts a still-priming tail smaller than one callback period");
    finish(output, 1);

    opened(output, {source_rate, bound, 0, true});
    require(output.pause(), "explicit pause takes over from startup pause");
    require(output.try_submit(frame) == Output::Submit::accepted && output.finish_input() &&
            output.poll_drain() == Output::Drain::pending, "finish does not release an explicit pause");
    require_priming(output, 1);
    require(output.resume(), "explicit resume releases the explicitly paused tail");
    finish(output, 1);

    opened(output, {device_rate, 3, 0, true});
    require(output.info().device.freq == device_rate && output.info().stream_output.freq == device_rate &&
            output.info().device_buffer_frames > 3,
            "limited-bound case requires matching rates and a period larger than the bound");
    require(SDL_SetAudioPostmixCallback(output.info().logical_device, Postmix::observe, &postmix),
            "observe PCM read by the actual SDL dummy consumer");
    const std::array<std::int16_t, 4> first{4096, -4096, 8192, -8192};
    const std::array<std::int16_t, 4> second{12288, -12288, 16384, -16384};
    require(output.try_submit(first) == Output::Submit::accepted, "accept the first limited-bound block");
    require_priming(output, 2);
    require(output.try_submit(second) == Output::Submit::would_block &&
            !SDL_AudioDevicePaused(output.info().logical_device),
            "whole block backpressure releases startup pause without raising the queue bound");
    until([&] {
        const auto result = output.try_submit(second);
        require(result != Output::Submit::error, "retry after priming backpressure");
        return result == Output::Submit::accepted;
    }, "limited-bound consumer did not make room for a whole block");
    until([&] { return postmix.frames.load() >= 4 || postmix.mismatch.load(); },
          "dummy consumer did not receive every submitted PCM frame");
    finish(output, 4);
    require(postmix.frames.load() == 4 && !postmix.mismatch.load(), "dummy consumed exact PCM without loss or repetition");
}

void dummy_large_playback_period() {
    struct Mix {
        std::atomic<unsigned> periods{0};
        std::atomic<bool> gap{false};
        static void SDLCALL observe(void* userdata, const SDL_AudioSpec* spec, float* samples, int bytes) {
            auto& self = *static_cast<Mix*>(userdata);
            if (self.periods.load() >= 3) return; // Ignore silence after finishing.
            if (spec->channels != 2 || spec->format != SDL_AUDIO_F32 ||
                bytes != 8192 * 2 * static_cast<int>(sizeof(float))) {
                self.gap.store(true);
                return;
            }
            for (int i = 0; i < 8192 * 2; i += 2) {
                if (samples[i] < .01f || samples[i + 1] > -.01f) {
                    self.gap.store(true);
                    break;
                }
            }
            self.periods.fetch_add(1);
        }
    } mix;
    require(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "8192", SDL_HINT_OVERRIDE),
            "request a large software playback period");
    Output output;
    opened(output, {32006, 4096, 0, true, 1024});
    require(output.info().device_buffer_frames == 8192, "dummy must obtain the actual large device period");
    require(SDL_SetAudioPostmixCallback(output.info().logical_device, Mix::observe, &mix),
            "observe sustained software playback after startup priming");
    std::array<std::int16_t, 1072> block{};
    for (std::size_t i = 0; i < block.size(); i += 2) {
        block[i] = 8192;
        block[i + 1] = -8192;
    }
    std::uint64_t accepted = 0;
    until([&] {
        if (mix.gap.load() || mix.periods.load() >= 3) return true;
        for (int put = 0; put < 32; ++put) {
            const auto result = output.try_submit(block);
            require(result != Output::Submit::error, "accept whole blocks or backpressure at the large period");
            if (result == Output::Submit::would_block) break;
            accepted += block.size() / 2;
        }
        return false;
    }, "large-period software consumer did not make sustained progress");
    require(!mix.gap.load(), "a full source queue must not starve successive large device callbacks");
    finish(output, accepted);
}

void dummy_resampler_backpressure(int source_rate) {
    Output output;
    const Output::Config config{source_rate, 3, 0, true};
    const std::array<std::int16_t, 4> block{4096, -4096, 8192, -8192};
    opened(output, config);
    require(output.info().source.freq != output.info().stream_output.freq,
            "limited-bound conversion test requires actual resampling");
    require(output.try_submit(block) == Output::Submit::accepted, "accept the first two-frame block");
    const auto queued = output.query();
    require(queued && queued.paused && queued.accepted_source_frames == 2 &&
            queued.queued_source_frames == 2 && queued.available_output_bytes == 0,
            "SDL retains the first two frames without producing output");
    require(output.try_submit(block) == Output::Submit::error &&
            output.state() == Output::State::failed && output.error().kind == Output::ErrorKind::invalid_argument &&
            std::string_view(output.error().operation.data()) == "try_submit",
            "a whole block that cannot fit or make progress fails instead of blocking forever");
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted &&
            output.error().kind == Output::ErrorKind::invalid_argument,
            "close aborts and retains the incompatible-block failure");

    opened(output, config);
    require(output.try_submit(block) == Output::Submit::accepted &&
            output.try_submit(std::span{block}.first<2>()) == Output::Submit::accepted,
            "the final frame fits despite SDL needing more source input");
    finish(output, 3);
}

struct FirstPostmixPeriod {
    std::binary_semaphore ready{0};
    bool observed = false;
    bool valid = false;
    bool silent = false;

    static void SDLCALL observe(void* userdata, const SDL_AudioSpec* spec, float* data, int bytes) {
        auto& self = *static_cast<FirstPostmixPeriod*>(userdata);
        if (self.observed) return;  // Only the dummy device's playback thread accesses this.
        self.observed = true;
        self.valid = spec->format == SDL_AUDIO_F32 && bytes > 0 && bytes % sizeof(float) == 0;
        if (self.valid) {
            self.silent = std::ranges::all_of(
                std::span(data, static_cast<std::size_t>(bytes) / sizeof(float)),
                [](float sample) { return sample == 0.0f; });
        }
        self.ready.release();
    }
};

void dummy_rejects_partial_put(int device_rate) {
    FirstPostmixPeriod postmix;
    Output output;
    constexpr std::size_t frames = sdl_queue_chunk_bytes / (2 * sizeof(std::int16_t)) + 1;
    const std::vector<std::int16_t> pcm(frames * 2, 8192);
    opened(output, {device_rate, frames, 0, true});
    const auto logical = output.info().logical_device;
    require(output.info().stream_output.freq == device_rate && SDL_AudioDevicePaused(logical),
            "partial-put test requires a paused matching-rate consumer");
    require(SDL_SetAudioPostmixCallback(logical, FirstPostmixPeriod::observe, &postmix),
            "observe the actual dummy consumer after a failed put");

    // SDL copies one full chunk into the queue before asking for the next.
    queue_allocations_until_failure = 2;
    const auto result = output.try_submit(pcm);
    require(std::exchange(queue_allocations_until_failure, 0) == 0,
            "the second SDL queue-chunk allocation must fail");
    require(result == Output::Submit::error && output.state() == Output::State::failed &&
            output.error().kind == Output::ErrorKind::sdl_failure &&
            std::string_view(output.error().operation.data()) == "SDL_PutAudioStreamData" &&
            std::string_view(output.error().message.data()) == "Out of memory",
            "partial SDL put must report the original allocation failure");

    // Resume only SDL, bypassing the terminal transport state so the real
    // consumer exposes any leftover prefix. This does not flush or clear it.
    require(SDL_ResumeAudioDevice(logical), "resume the SDL dummy consumer after rejection");
    require(postmix.ready.try_acquire_for(std::chrono::seconds(5)) && postmix.valid,
            "dummy consumer must produce a real postmix period after rejection");
    require(postmix.silent, "rejected PCM reached the SDL dummy postmix");

    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted &&
            std::string_view(output.error().message.data()) == "Out of memory",
            "close aborts and retains the first SDL allocation failure");
}

void dummy() {
    Output output;
    opened(output);
    const auto logical = output.info().logical_device;
    const auto device_rate = output.info().device.freq;
    const int converted_source_rate = output.info().stream_output.freq == 32006 ? 44100 : 32006;
    require(!output.query().paused, "default configuration starts without preroll");
    submit_and_consume(output);
    finish(output, 256);

    SDL_AudioSpec preferred{};
    require(SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &preferred, nullptr) &&
            preferred.freq > 0, "read the unopened dummy endpoint's preferred sample rate");
    const int faster_source = 2 * preferred.freq;
    opened(output, {faster_source, 256, 0});
    require(output.info().source.freq == faster_source && output.info().device.freq == preferred.freq &&
            output.info().stream_output.freq == preferred.freq,
            "opening playback preserves the preferred device rate without changing the producer");
    submit_and_consume(output);
    finish(output, 256);

    // SDL accepts logical IDs in its open API, but this transport's explicit
    // endpoint contract accepts only currently enumerated physical playback IDs.
    opened(output, {converted_source_rate, 256, first_playback(false)});
    require(output.info().source.freq != output.info().stream_output.freq,
            "manual backpressure test requires actual resampling");
    Output rejected;
    require(!rejected.open({32006, 256, output.info().logical_device}) &&
            rejected.error().kind == Output::ErrorKind::unavailable_device &&
            rejected.info().logical_device == 0, "explicit logical ID is rejected, never redirected to a default");
    rejected.close();
    require(!rejected.open({32006, 256, logical}) &&
            rejected.error().kind == Output::ErrorKind::unavailable_device,
            "closed/stale logical ID must fail without default fallback");
    rejected.close();
    require(!rejected.open({32006, 256, SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK}) &&
            rejected.error().kind == Output::ErrorKind::unavailable_device,
            "nonzero explicit endpoint field cannot smuggle in a default sentinel");
    rejected.close();
    require(!rejected.open({32006, 256, 0x12345678u}) &&
            rejected.error().kind == Output::ErrorKind::unavailable_device,
            "missing explicit endpoint fails closed despite an available default");
    rejected.close();
    submit_and_consume(output);
    finish(output, 256);
    dummy_priming(device_rate);
    dummy_resampler_backpressure(converted_source_rate);
    dummy_rejects_partial_put(device_rate);
    dummy_large_playback_period();
}
std::string command() {
    std::string line;
    require(bool(std::getline(std::cin, line)) && !line.empty(), "isolated routing controller closed before completing the protocol");
    return line;
}
void priming_migration() {
    // A private daemon changes the default while the single actual output is
    // still paused. Reopen its new physical endpoint with a larger period.
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio", "this test requires the isolated PulseAudio backend");
    const char* name = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    require(name != nullptr, "opening default must have an identity");
    const std::string opening_name(name);
    std::cout << "STARTUP_DEFAULT\t" << opening_name << std::endl;
    const auto destination = command();
    require(destination != opening_name, "startup migration requires distinct endpoints");
    require(SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256"), "select smaller opening period");
    constexpr int source_rate = 32006;
    constexpr std::size_t bound = 16384;
    Output output;
    opened(output, {source_rate, bound, 0, true});
    const auto logical = output.info().logical_device;
    const auto opening = output.info().device;
    const int opening_period = output.info().device_buffer_frames;
    const auto input_frames = [](const SDL_AudioSpec& device, int period, int conversion_rate) {
        return (std::uint64_t{static_cast<unsigned>(period)} * source_rate + device.freq - 1) /
            device.freq + (source_rate == conversion_rate ? 0 : 7);
    };
    const auto before = input_frames(opening, opening_period, output.info().stream_output.freq);
    require(before > 1 && before < bound, "opening period must fit preroll test bound");
    const std::vector<std::int16_t> leading(static_cast<std::size_t>(before - 1) * 2, 2048);
    require(output.try_submit(leading) == Output::Submit::accepted, "queue input on the opening default");
    require_priming(output, static_cast<std::size_t>(before - 1));
    require(SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024"), "select larger destination period");
    std::cout << "STARTUP_OPEN\t" << logical << std::endl;
    require(command() == "MIGRATE", "expected an actual default migration while paused");
    until([&] { return named(logical, destination); }, "paused logical device did not migrate");
    SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
    SDL_AudioSpec live{};
    int live_period = 0;
    require(SDL_GetAudioDeviceFormat(logical, &live, &live_period) && live.freq > 0 && live_period > 0,
            "read actual migrated callback period");
    const auto after = input_frames(live, live_period, live.freq);
    require(after > before && after <= bound, "destination period must require more source frames");
    std::cout << "STARTUP_PERIODS\t" << opening_period << '/' << before << '\t' << live_period << '/' << after << std::endl;
    require(command() == "DRAIN", "wait for the real migrated Pulse stream rate before releasing input");
    const std::array<std::int16_t, 2> frame{4096, -4096};
    require(output.try_submit(frame) == Output::Submit::accepted, "accept the frame after default migration");
    require(output.query().paused && SDL_AudioDevicePaused(logical),
            "paused migration resumed on the smaller opening period");
    require_priming(output, static_cast<std::size_t>(before));
    const std::vector<std::int16_t> remainder(static_cast<std::size_t>(after - before) * 2, -2048);
    require(output.try_submit(remainder) == Output::Submit::accepted && !output.query().paused,
            "accumulating one migrated period releases the startup pause");
    finish(output, after);
    std::cout << "STARTUP_MIGRATION_PASS" << std::endl;
}

void routing() {
    // An external private-daemon fixture owns all backend configuration. The
    // first endpoint is discovered, never assumed from PulseAudio list order.
    // No synthetic SDL events or substituted audio API are used in this mode.
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio", "routing test requires the isolated PulseAudio backend");
    const auto physical = first_playback(true);
    const char* name = SDL_GetAudioDeviceName(physical);
    require(name != nullptr, "enumerated endpoint has a name");
    const std::string first_name(name);
    std::cout << "FIRST\t" << first_name << std::endl;
    const std::string target_name = command();
    require(target_name != first_name, "fixture must choose a default different from SDL's first enumerated endpoint");
    until([&] { return named(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, target_name); }, "fixture's non-first default did not reach SDL");

    Output automatic, pinned;
    opened(automatic);
    opened(pinned, {32006, 256, physical});
    const auto automatic_id = automatic.info().logical_device;
    const auto pinned_id = pinned.info().logical_device;
    require(named(automatic_id, target_name) && named(pinned_id, first_name),
            "ordinary consumer must open the actual non-first default while explicit consumer stays pinned");
    submit_and_consume(automatic);
    std::cout << "OPEN\t" << automatic_id << '\t' << pinned_id << std::endl;

    // Controller observes actual backend sink-input routing, changes its private
    // default to FIRST, then sends MIGRATE. Logical handles must stay stable.
    require(command() == "MIGRATE", "expected private default-change phase");
    until([&] { return named(automatic_id, first_name); }, "default logical consumer did not migrate to the changed default");
    require(automatic.info().logical_device == automatic_id &&
            automatic.state() == Output::State::ready && named(pinned_id, first_name),
            "default migration preserves logical ownership and explicit pinning");
    std::cout << "MIGRATED" << std::endl;

    // Controller removes FIRST: PulseAudio returns to the surviving target.
    // Real SDL physical/logical removal events must fail only the pinned run.
    require(command() == "REMOVE", "expected private endpoint-removal phase");
    until([&] {
        return named(automatic_id, target_name) && pinned.state() == Output::State::failed;
    }, "default did not migrate off removed hardware or explicit consumer did not fail");
    require(automatic.state() == Output::State::ready &&
            pinned.error().kind == Output::ErrorKind::disconnected,
            "physical removal must not kill migratable default playback or redirect the explicit consumer");
    const auto rejected_pcm = std::array<std::int16_t, 2>{1, -1};
    require(pinned.try_submit(rejected_pcm) == Output::Submit::error, "removed explicit endpoint cannot silently accept redirected PCM");
    const auto closed = pinned.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted, "removed explicit consumer retains failure through close");
    finish(automatic, 256);
    // Reopening the removed physical endpoint must still not choose the survivor.
    require(!pinned.open({32006, 256, physical}) &&
            pinned.error().kind == Output::ErrorKind::unavailable_device,
            "removed explicit endpoint cannot reopen through fallback");
    pinned.close();
    std::cout << "ROUTING_PASS" << std::endl;
}

void wait_for_removal(SDL_AudioDeviceID device, bool recording,
                      const char* message = "SDL did not report removal of the expected physical endpoint") {
    until([&] {
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED &&
                event.adevice.recording == recording && event.adevice.which == device) return true;
        }
        return false;
    }, message);
}

SDL_AudioDeviceID physical_named(std::string_view name, bool recording) {
    auto* ids = recording ? SDL_GetAudioRecordingDevices(nullptr) : SDL_GetAudioPlaybackDevices(nullptr);
    SDL_AudioDeviceID found = 0;
    if (ids) {
        for (auto* id = ids; *id; ++id) {
            if (named(*id, name)) { found = *id; break; }
        }
        SDL_free(ids);
    }
    return found;
}

void pulse_direction_removal() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "directional removal requires the isolated PulseAudio backend");
    const auto original = physical_named("IsleFirst", false);
    const auto source = physical_named("IsleInput", true);
    const auto surviving_source = physical_named("IsleOtherInput", true);
    require(original && source && surviving_source, "initial private Pulse endpoint identities");
    Output output;
    opened(output);
    const auto logical = output.info().logical_device;
    require(named(logical, "IsleFirst"), "logical output belongs to the original default");
    submit_and_consume(output);
    std::cout << "REMOVE_SOURCE" << std::endl;
    require(command() == "REMOVED", "expected independent recording endpoint removal");
    wait_for_removal(source, true);
    require(!physical_named("IsleInput", true) &&
            physical_named("IsleFirst", false) == original && output.state() == Output::State::ready,
            "recording endpoint removal must preserve playback with the same backend index");

    std::cout << "SELECT_SURVIVOR" << std::endl;
    require(command() == "MIGRATE", "expected independent playback default change");
    until([&] { return named(logical, "IsleSurvivor"); }, "logical output never migrated");
    const auto survivor = physical_named("IsleSurvivor", false);
    require(survivor != 0, "actual surviving playback identity");
    std::cout << "MIGRATED" << std::endl;
    require(command() == "REMOVED", "expected removal of the old endpoint and its monitor");
    wait_for_removal(original, false);
    require(!physical_named("IsleFirst", false) && physical_named("IsleSurvivor", false) == survivor &&
            physical_named("IsleOtherInput", true) == surviving_source &&
            output.state() == Output::State::ready,
            "old sink or monitor removal must preserve the surviving playback and recording endpoints");
    constexpr std::array<std::int16_t, 2> pcm{1200, -2300};
    until([&] {
        const auto result = output.try_submit(pcm);
        require(result != Output::Submit::error, "real survivor rejected output after old sink removal");
        return result == Output::Submit::accepted;
    }, "real survivor did not accept new PCM");
    finish(output, 257);
    std::cout << "PULSE_DIRECTION_REMOVAL_PASS" << std::endl;
}

void pulse_daemon_loss() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "daemon loss requires the isolated PulseAudio backend");
    const std::array endpoints{physical_named("IsleFirst", false), physical_named("IsleFallback", false),
                               physical_named("IsleInput", true)};
    require(endpoints[0] && endpoints[1] && endpoints[0] != endpoints[1] && endpoints[2],
            "daemon loss needs an active default and unopened playback and recording endpoints");

    Output output;
    opened(output);
    require(named(output.info().logical_device, "IsleFirst"), "actual stream uses the intended default");
    submit_and_consume(output);
    std::cout << "STOP_DAEMON" << std::endl;
    require(command() == "DAEMON_EXITED", "expected the private PulseAudio daemon to exit");

    std::array<bool, 3> removed{};
    until([&] {
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED) continue;
            for (std::size_t i = 0; i < endpoints.size(); ++i) {
                removed[i] |= event.adevice.which == endpoints[i] && event.adevice.recording == (i == 2);
            }
        }
        auto* playback = SDL_GetAudioPlaybackDevices(nullptr);
        auto* recording = SDL_GetAudioRecordingDevices(nullptr);
        const bool empty = playback && !playback[0] && recording && !recording[0];
        SDL_free(playback);
        SDL_free(recording);
        return empty && std::all_of(removed.begin(), removed.end(), [](bool value) { return value; });
    }, "dead PulseAudio server left endpoints enumerated or did not report their removal");

    constexpr std::array<std::int16_t, 2> pcm{1200, -2300};
    require(output.try_submit(pcm) == Output::Submit::error &&
            output.error().kind == Output::ErrorKind::disconnected && !output.query() &&
            !output.finish_input() && output.poll_drain() == Output::Drain::error,
            "the dead backend must reject new PCM and cannot earn stream drain credit");
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted,
            "daemon loss must close as failed and aborted");
    std::cout << "PULSE_DAEMON_LOSS_PASS" << std::endl;
}

void pulse_active_stream_loss() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "active stream loss requires the isolated PulseAudio backend");
    require(named(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, "IsleFirst") &&
            physical_named("IsleFallback", false) != 0,
            "active stream loss needs the selected default and an alternate endpoint");

    Output output;
    opened(output);
    const auto logical = output.info().logical_device;
    require(named(logical, "IsleFirst"), "logical output belongs to the selected default");
    submit_and_consume(output);
    until([&] {
        const auto live = output.query();
        require(live && live.accepted_source_frames == 256, "actual Pulse playback must remain healthy before stream loss");
        return live.queued_source_frames < 256;
    }, "Pulse playback did not consume the submitted PCM");
    std::cout << "PULSE_ACTIVE_STREAM_LIVE" << std::endl;
    const auto loss = command();
    if (loss == "UNPLUG_NO_RESCUE") {
        until([&] { return named(logical, "IsleFallback"); },
              "SDL must migrate even when the lost physical sink's input was killed");
        const auto queue = output.query();
        require(queue && queue.accepted_source_frames == 256 &&
                output.info().logical_device == logical,
                "migration must preserve healthy logical ownership and the accepted frame count");
        constexpr std::array<std::int16_t, 2> pcm{2050, -2400};
        require(output.try_submit(pcm) == Output::Submit::accepted, "playback after real fallback migration");
        finish(output, 257);
        std::cout << "PULSE_UNPLUG_NO_RESCUE_PASS" << std::endl;
        return;
    }
    if (loss == "CLOSE_REOPEN" || loss == "CLOSE_AUDIO") {
        // No event pumping between the real backend loss and retirement.
        // Events survive audio teardown and must not poison a subsequent open.
        require(output.close().disposition == Output::CloseDisposition::aborted,
                "an unflushed closing stream cannot earn drain credit");
        if (loss == "CLOSE_AUDIO") {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            SDL_PumpEvents();
            require(SDL_InitSubSystem(SDL_INIT_AUDIO), SDL_GetError());
        }
        opened(output);
        require(named(output.info().logical_device, "IsleFirst") && output.info().logical_device != logical,
                "fresh playback must acquire a new logical owner on the still present sink");
        SDL_PumpEvents();
        submit_and_consume(output);
        finish(output, 256);
        std::cout << "PULSE_ACTIVE_STREAM_REOPEN_PASS" << std::endl;
        return;
    }
    require(loss == "INPUT_KILLED", "expected confirmed termination of the private Pulse playback stream");

    wait_for_removal(logical, false, "SDL did not report removal of the terminated logical Pulse device");
    constexpr std::array<std::int16_t, 2> pcm{1200, -2300};
    require(output.try_submit(pcm) == Output::Submit::error && output.state() == Output::State::failed &&
            output.error().kind == Output::ErrorKind::disconnected &&
            std::string_view(output.error().operation.data()) == "SDL_EVENT_AUDIO_DEVICE_REMOVED" &&
            !output.query() && !output.finish_input() && output.poll_drain() == Output::Drain::error,
            "a killed Pulse stream must reject new PCM and cannot earn stream drain credit");

    std::cout << "PULSE_ACTIVE_STREAM_REMOVED" << std::endl;
    require(command() == "CLOSE", "fixture must inspect the private server with the failed output still open");
    const auto start = std::chrono::steady_clock::now();
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted &&
            std::chrono::steady_clock::now() - start < std::chrono::seconds(2),
            "closing the dead Pulse stream must promptly fail and abort");
    std::cout << "PULSE_ACTIVE_STREAM_LOSS_PASS" << std::endl;
}

void pulse_suspended_close() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "suspended playback close requires the private PulseAudio backend");

    Output output;
    opened(output, {32006, 16384});
    const auto logical = output.info().logical_device;
    const std::array<std::int16_t, 512> warm{};
    require(output.try_submit(warm) == Output::Submit::accepted, "warm up the actual Pulse playback stream");
    until([&] {
        const auto live = output.query();
        require(live && live.accepted_source_frames == 256, "playback must be healthy before suspension");
        return live.queued_source_frames < 256;
    }, "actual Pulse playback did not consume input before suspension");
    std::cout << "PULSE_SUSPEND_LIVE" << std::endl;
    require(command() == "SUSPENDED", "expected a confirmed live input on the suspended sink");

    const std::array<std::int16_t, 8192 * 2> pending{};
    require(output.try_submit(pending) == Output::Submit::accepted && output.finish_input(),
            "queue and flush the pending block while the server is suspended");
    // Allow any last request already issued before suspension to be consumed.
    SDL_Delay(140);
    require(output.poll_drain() == Output::Drain::pending, "suspended playback must retain unfinished input");
    const auto closed = output.close();
    require(!closed.failed && closed.disposition == Output::CloseDisposition::aborted,
            "closing pending playback must abort without inventing a device failure or drain");
    std::cout << "PULSE_SUSPEND_CLOSED" << std::endl;
    require(command() == "RESUMED", "expected the private software sink to resume after close");

    opened(output);
    require(output.info().logical_device != logical && named(output.info().logical_device, "IsleFirst"),
            "a fresh stream must open on the same sink");
    submit_and_consume(output);
    finish(output, 256);
    std::cout << "PULSE_SUSPENDED_CLOSE_PASS" << std::endl;
}

void pulse_failed_default_migration() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "failed default migration requires the isolated PulseAudio backend");
    const auto original = physical_named("IsleFirst", false);
    const auto rescue = physical_named("IsleRescue", false);
    require(original && rescue && original != rescue, "failure fixture needs two real playback endpoints");

    Output output;
    opened(output);
    const auto logical = output.info().logical_device;
    require(named(logical, "IsleFirst"), "logical output must open on the original default");
    std::cout << "REMOVE_MIGRATION_DEFAULT" << std::endl;
    require(command() == "REMOVED", "expected real removal of the original default");
    wait_for_removal(original, false);
    require(!physical_named("IsleFirst", false) && physical_named("IsleRescue", false) == rescue &&
            named(logical, "IsleFirst"),
            "physical loss must leave the original logical identity and a real rescue endpoint");
    std::cout << "OLD_PHYSICAL_REMOVED" << std::endl;
    require(command() == "RESCUE_REFUSED", "fixture must witness real Pulse playback admission being refused");
    until([&] { return named(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, "IsleRescue"); },
          "SDL never selected the real rescue endpoint as its new default");

    // Let SDL publish the checked logical loss on the event thread. If it
    // never arrives, still probe submission and drain to expose false credit.
    const auto deadline = SDL_GetTicks() + 2500;
    until([&] { return output.state() == Output::State::failed || SDL_GetTicks() >= deadline; },
          "could not check logical removal after refused migration");
    std::array<std::int16_t, 384> pcm{};
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<std::int16_t>(static_cast<int>((i * 6193u + 4057u) & 8191u) - 4096);
    }
    const auto submit = output.try_submit(pcm);
    if (submit == Output::Submit::accepted) {
        finish(output, pcm.size() / 2);
        throw std::runtime_error("refused Pulse rescue accepted 192 PCM frames and falsely reported successful drain");
    }
    require(submit == Output::Submit::error && output.state() == Output::State::failed &&
            output.error().kind == Output::ErrorKind::disconnected &&
            std::string_view(output.error().operation.data()) == "SDL_EVENT_AUDIO_DEVICE_REMOVED" &&
            !output.query() && !output.finish_input() && output.poll_drain() == Output::Drain::error,
            "refused Pulse rescue must disconnect and reject both new PCM and drain credit");
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted,
            "refused Pulse rescue must close as failed and aborted");
    std::cout << "PULSE_FAILED_DEFAULT_MIGRATION_PASS" << std::endl;
}

void pulse_replace_default() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "default replacement requires the isolated PulseAudio backend");
    const auto original = physical_named("IsleFirst", false);
    require(original != 0, "original private sink identity");
    Output output;
    opened(output);
    const auto logical = output.info().logical_device;
    require(named(logical, "IsleFirst"), "output must use the original default");
    submit_and_consume(output);
    std::cout << "REPLACE_DEFAULT" << std::endl;
    require(command() == "REPLACED", "expected replacement while SDL could not observe the intermediate default");
    until([&] { return physical_named("IsleRestored", false) != 0; },
          "SDL did not enumerate the replacement physical endpoint");
    require(physical_named("IsleRestored", false) != original, "replacement must use a fresh physical identity");
    until([&] { return named(logical, "IsleRestored"); },
          "original logical handle did not migrate to the same-name replacement");
    std::cout << "ROUTED_REPLACEMENT" << std::endl;
    require(command() == "DRAIN", "fixture must verify actual PulseAudio routing before drain");
    constexpr std::array<std::int16_t, 2> pcm{1200, -2300};
    until([&] {
        const auto result = output.try_submit(pcm);
        require(result != Output::Submit::error, "replacement default rejected new PCM");
        return result == Output::Submit::accepted;
    }, "replacement default did not accept new PCM");
    finish(output, 257);
    std::cout << "PULSE_REPLACE_DEFAULT_PASS" << std::endl;
}

void pulse_default_loss() {
    require(std::string_view(SDL_GetCurrentAudioDriver()) == "pulseaudio",
            "default loss requires the isolated PulseAudio backend");
    const auto no_playback = [] {
        auto* devices = SDL_GetAudioPlaybackDevices(nullptr);
        const bool empty = devices && devices[0] == 0;
        SDL_free(devices);
        return empty;
    };
    require(no_playback(), "private server must start without a playback endpoint");
    Output output;
    require(!output.open({32006, 256, 0}), "cannot open playback on an empty server");
    output.close();

    std::cout << "EMPTY" << std::endl;
    const auto name = command();
    until([&] { return named(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, name); }, "new default did not reach SDL");
    const auto original = first_playback(false);
    opened(output);
    submit_and_consume(output);
    std::cout << "REMOVE_DEFAULT" << std::endl;
    require(command() == "REMOVED", "expected removal of the last endpoint");
    wait_for_removal(original, false);
    require(no_playback(), "SDL must see zero playback endpoints after the removal");
    const std::array<std::int16_t, 2> pcm{1200, -2300};
    require(output.try_submit(pcm) == Output::Submit::error &&
            output.error().kind == Output::ErrorKind::disconnected &&
            output.poll_drain() == Output::Drain::error,
            "last Pulse endpoint loss rejects new PCM and drain credit");
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted,
            "missing Pulse default closes failed and aborted");

    std::cout << "RESTORE_DEFAULT" << std::endl;
    const auto replacement = command();
    until([&] { return named(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, replacement); },
          "SDL did not adopt the recreated default with the same server name");
    require(first_playback(false) != original, "recreated endpoint must have a new physical SDL identity");
    opened(output);
    require(named(output.info().logical_device, replacement), "fresh stream must use the recreated endpoint");
    submit_and_consume(output);
    finish(output, 256);
    std::cout << "PULSE_DEFAULT_LOSS_PASS" << std::endl;
}
#ifdef __linux__
void last_default_loss() {
    // A private anonymous file cannot block the disk mixer waiting for a reader.
    // Sealing it against writes makes that real SDL backend disconnect.
    struct Destination {
        int fd = memfd_create("isle-playback", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        ~Destination() { if (fd >= 0) ::close(fd); }
    } sink;
    require(sink.fd >= 0, "create the private playback destination");
    const auto path = std::string("/proc/self/fd/") + std::to_string(sink.fd);
    require(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "disk", SDL_HINT_OVERRIDE) &&
            SDL_SetHintWithPriority(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, path.c_str(), SDL_HINT_OVERRIDE) &&
            SDL_SetHintWithPriority(SDL_HINT_AUDIO_DISK_TIMESCALE, "1", SDL_HINT_OVERRIDE),
            "select the isolated SDL disk playback endpoint");
    require(SDL_Init(SDL_INIT_AUDIO | SDL_INIT_EVENTS), SDL_GetError());
    const auto physical = first_playback(false);
    Output output;
    opened(output, {32006, 256, 0, true});
    constexpr std::array<std::int16_t, 4> pcm{4200, -2100, 5900, -3100};
    require(output.pause() && output.try_submit(pcm) == Output::Submit::accepted && output.resume(),
            "default playback accepts stereo while the endpoint is present");
    require(fcntl(sink.fd, F_ADD_SEALS, F_SEAL_WRITE) == 0, "fail writes at the only backend destination");
    wait_for_removal(physical, false);
    auto* devices = SDL_GetAudioPlaybackDevices(nullptr);
    const bool empty = devices && devices[0] == 0;
    SDL_free(devices);
    require(empty, "there must be no surviving playback endpoint");
    // Keep the original output open: its logical device may still hold SDL's
    // disconnected physical device alive, but it must not admit a second run.
    Output second;
    require(!second.open({32006, 256, 0}) && second.info().logical_device == 0 &&
            second.error().kind == Output::ErrorKind::unavailable_device &&
            std::string_view(second.error().operation.data()) == "select playback device" &&
            second.error().message[0] != '\0',
            "opening the lost disk default must report SDL failure before admitting PCM");
    require(output.try_submit(pcm) == Output::Submit::error &&
            output.error().kind == Output::ErrorKind::disconnected && !output.query() &&
            !output.finish_input() && output.poll_drain() == Output::Drain::error,
            "no new PCM or drain credit may pass after the last default endpoint is lost");
    const auto closed = output.close();
    require(closed.failed && closed.disposition == Output::CloseDisposition::aborted,
            "a lost default endpoint must close as failed and aborted");
}
#endif

struct SdlLifetime {
    ~SdlLifetime() { SDL_Quit(); }
};
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view option = argc == 2 ? argv[1] : "";
#ifdef __linux__
        if (option == "--default-loss") {
            SdlLifetime lifetime;
            last_default_loss();
            return 0;
        }
#endif
        const bool route = option == "--routing";
        const bool migrate = option == "--startup-migration";
        const bool pulse_loss = option == "--pulse-default-loss";
        const bool pulse_directions = option == "--pulse-direction-removal";
        const bool pulse_replace = option == "--pulse-replace-default";
        const bool pulse_daemon = option == "--pulse-daemon-loss";
        const bool pulse_active_stream = option == "--pulse-active-stream-loss";
        const bool pulse_suspended = option == "--pulse-suspended-close";
        const bool pulse_failed_migration = option == "--pulse-failed-default-migration";
        const bool use_dummy = argc == 1;
        require(use_dummy || route || migrate || pulse_loss || pulse_directions || pulse_replace || pulse_daemon ||
                pulse_active_stream || pulse_suspended || pulse_failed_migration,
                "usage: audio-transport-tests [--routing|--startup-migration|--pulse-default-loss|"
                "--pulse-direction-removal|--pulse-replace-default|--pulse-daemon-loss|"
                "--pulse-active-stream-loss|--pulse-suspended-close|--pulse-failed-default-migration|"
                "--default-loss (Linux)]");
        if (use_dummy) {
            install_dummy_allocator();
            require(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE), "select isolated dummy backend");
        }
        SdlLifetime lifetime;
        require(SDL_Init(SDL_INIT_AUDIO | SDL_INIT_EVENTS), SDL_GetError());
        if (route) routing();
        else if (migrate) priming_migration();
        else if (pulse_loss) pulse_default_loss();
        else if (pulse_directions) pulse_direction_removal();
        else if (pulse_replace) pulse_replace_default();
        else if (pulse_daemon) pulse_daemon_loss();
        else if (pulse_active_stream) pulse_active_stream_loss();
        else if (pulse_suspended) pulse_suspended_close();
        else if (pulse_failed_migration) pulse_failed_default_migration();
        else dummy();
        std::cout << "audio transport tests passed (software endpoints; no physical Windows qualification)\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "audio transport test failure: " << error.what() << '\n';
        return 1;
    }
}

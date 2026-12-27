#include "35mmisle/audio_transport.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_version.h>

#include <algorithm>
#include <cstring>
#include <limits>

namespace isle::audio {
namespace {
constexpr std::size_t source_frame_bytes = 2 * sizeof(std::int16_t);
constexpr auto max_sdl_queue_frames = static_cast<std::size_t>(std::numeric_limits<int>::max()) / source_frame_bytes;
static_assert(source_frame_bytes == 4);

std::uint64_t source_period_frames(int source_rate, int device_rate, int period) noexcept {
    static_assert(std::numeric_limits<int>::digits <= 31);
    const auto ticks = static_cast<std::uint64_t>(period) * static_cast<std::uint64_t>(source_rate);
    const auto rate = static_cast<std::uint64_t>(device_rate);
    // SDL 3.4.2 resampling can retain up to seven right-hand source frames.
    return ticks / rate + (ticks % rate != 0) + (source_rate == device_rate ? 0 : 7);
}

template<std::size_t N>
void copy_text(std::array<char, N>& destination, const char* source) noexcept {
    const std::size_t length = source ? std::min(std::strlen(source), N - 1) : 0;
    if (length) std::memcpy(destination.data(), source, length);
    destination[length] = '\0';
}
} // namespace

SdlAudioOutput::~SdlAudioOutput() { close(); }

bool SdlAudioOutput::fail(ErrorKind kind, const char* operation, const char* message) noexcept {
    if (error_.kind == ErrorKind::none) {
        error_.kind = kind;
        copy_text(error_.operation, operation);
        copy_text(error_.message, message);
    }
    state_ = State::failed;
    return false;
}

bool SdlAudioOutput::fail_sdl(const char* operation) noexcept {
    // Copy on this thread before cleanup or any subsequent SDL call changes it.
    return fail(ErrorKind::sdl_failure, operation, SDL_GetError());
}

bool SDLCALL SdlAudioOutput::watch(void* userdata, SDL_Event* event) noexcept {
    if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event->adevice.recording) {
        auto& self = *static_cast<SdlAudioOutput*>(userdata);
        const auto physical = self.watched_physical_.load(std::memory_order_acquire);
        const auto logical = self.watched_logical_.load(std::memory_order_acquire);
        // Before the logical identity is published, any playback removal fails
        // closed. Afterwards the default can migrate away from a removed device.
        if (!logical || event->adevice.which == logical ||
            (physical && event->adevice.which == physical)) {
            self.removed_.store(true, std::memory_order_release);
        } else if (!physical && SDL_IsAudioDevicePhysical(event->adevice.which)) {
            self.default_removal_pending_.store(true, std::memory_order_release);
        }
    }
    return true;
}

bool SdlAudioOutput::consume_removal() noexcept {
    if (state_ == State::failed) return false;
    if (removed_.load(std::memory_order_acquire)) {
        return fail(ErrorKind::disconnected, "SDL_EVENT_AUDIO_DEVICE_REMOVED",
                    "Selected playback endpoint/logical device was removed (or removal raced opening)");
    }
    if (default_removal_pending_.load(std::memory_order_acquire) &&
        default_removal_pending_.exchange(false, std::memory_order_acquire)) {
        // SDL can keep the default logical stream alive and discard audio until
        // migration. Check on the owner, not inside the SDL event watch.
        auto* devices = SDL_GetAudioPlaybackDevices(nullptr);
        if (!devices) return fail_sdl("SDL_GetAudioPlaybackDevices");
        const bool has_playback = devices[0] != 0;
        SDL_free(devices);
        if (!has_playback) {
            return fail(ErrorKind::disconnected, "SDL_EVENT_AUDIO_DEVICE_REMOVED",
                        "No playback endpoints remain for the default audio stream");
        }
    }
    return true;
}

void SdlAudioOutput::cleanup() noexcept {
    priming_ = false;
    if (watching_) {
        // SDL 3.4.2 SDL_eventwatch.c holds the same watch-list mutex throughout
        // dispatch and removal. On this non-callback owner, removal fences any
        // in-flight invocation before userdata can die. Keep this object alive
        // through removal; do not unregister/close from the callback itself.
        SDL_RemoveEventWatch(watch, this);
        watching_ = false;
        consume_removal();
    }
    // Unregister BEFORE destruction: self-close is not an endpoint failure.
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
    if (owns_audio_) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        owns_audio_ = false;
    }
}

bool SdlAudioOutput::open(Config config) noexcept {
    if (state_ != State::closed) {
        return fail(ErrorKind::invalid_state, "open", "Close the existing run before opening another");
    }
    error_ = {};
    info_ = {};
    close_result_ = {};
    accepted_source_frames_ = 0;
    paused_ = false;
    watched_physical_.store(0, std::memory_order_release);
    watched_logical_.store(0, std::memory_order_release);
    removed_.store(false, std::memory_order_release);
    default_removal_pending_.store(false, std::memory_order_release);
    if (config.source_rate <= 0 || !config.max_queued_source_frames ||
        config.max_queued_source_frames > max_sdl_queue_frames ||
        config.max_source_block_frames > max_sdl_queue_frames) {
        return fail(ErrorKind::invalid_argument, "open", "Positive source rate and input bounds <= INT_MAX / 4 frames required");
    }
    info_.sdl_version = SDL_GetVersion();
    info_.source = {SDL_AUDIO_S16, 2, config.source_rate};
    info_.max_queued_source_frames = config.max_queued_source_frames;
    max_source_block_frames_ = config.max_source_block_frames;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return fail_sdl("SDL_InitSubSystem(SDL_INIT_AUDIO)");
    owns_audio_ = true;
    if (!SDL_EventEnabled(SDL_EVENT_AUDIO_DEVICE_REMOVED) || SDL_GetEventFilter(nullptr, nullptr)) {
        fail(ErrorKind::invalid_state, "SDL event configuration", "Removal events must be enabled and no global event filter installed");
        cleanup();
        return false;
    }
    if (!SDL_AddEventWatch(watch, this)) {
        fail_sdl("SDL_AddEventWatch");
        cleanup();
        return false;
    }
    watching_ = true;
    const SDL_AudioDeviceID selected = config.physical_device ?
        config.physical_device : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    {
        int count = 0;
        SDL_AudioDeviceID* devices = SDL_GetAudioPlaybackDevices(&count);
        if (!devices) {
            fail_sdl("SDL_GetAudioPlaybackDevices");
            cleanup();
            return false;
        }
        const bool found = config.physical_device ?
            std::find(devices, devices + count, selected) != devices + count : count != 0;
        SDL_free(devices);
        if (!found) {
            fail(ErrorKind::unavailable_device, "select playback device", config.physical_device ?
                 "Requested physical endpoint is not enumerated; no fallback attempted" :
                 "No playback endpoints are enumerated for the system default");
            cleanup();
            return false;
        }
    }
    if (config.physical_device) {
        info_.physical_device = selected;
        watched_physical_.store(selected, std::memory_order_release);
    }
    const char* driver = SDL_GetCurrentAudioDriver();
    if (!driver) {
        fail(ErrorKind::invalid_state, "SDL_GetCurrentAudioDriver", "Audio subsystem has no selected driver");
        cleanup();
        return false;
    }
    copy_text(info_.driver, driver);
    if (!consume_removal()) {
        cleanup();
        return false;
    }
    // Let SDL open the endpoint in its preferred format. Passing the producer's
    // format here also requests it from the device and can add a second resampler.
    stream_ = SDL_OpenAudioDeviceStream(selected, nullptr, nullptr, nullptr);
    if (!stream_) {
        fail_sdl("SDL_OpenAudioDeviceStream");
        cleanup();
        return false;
    }
    paused_ = true;
    if (!SDL_SetAudioStreamFormat(stream_, &info_.source, nullptr)) {
        fail_sdl("SDL_SetAudioStreamFormat");
        cleanup();
        return false;
    }
    info_.logical_device = SDL_GetAudioStreamDevice(stream_);
    if (!info_.logical_device) {
        fail_sdl("SDL_GetAudioStreamDevice");
        cleanup();
        return false;
    }
    watched_logical_.store(info_.logical_device, std::memory_order_release);
    // Resolve the opening name through the actual logical device, not a second
    // default lookup that could already refer to a different endpoint.
    const char* name = SDL_GetAudioDeviceName(info_.logical_device);
    if (!name) {
        fail_sdl("SDL_GetAudioDeviceName");
        cleanup();
        return false;
    }
    copy_text(info_.device_name, name);
    if (!SDL_GetAudioDeviceFormat(info_.logical_device, &info_.device, &info_.device_buffer_frames)) {
        fail_sdl("SDL_GetAudioDeviceFormat");
        cleanup();
        return false;
    }
    SDL_AudioSpec source{};
    if (!SDL_GetAudioStreamFormat(stream_, &source, &info_.stream_output)) {
        fail_sdl("SDL_GetAudioStreamFormat");
        cleanup();
        return false;
    }
    if (source.format != SDL_AUDIO_S16 || source.channels != 2 || source.freq != config.source_rate ||
        info_.device.freq <= 0 || info_.device.channels <= 0 || !info_.device.format ||
        info_.stream_output.freq <= 0 || info_.stream_output.channels <= 0 || !info_.stream_output.format ||
        info_.device_buffer_frames <= 0) {
        fail(ErrorKind::invalid_state, "validate opening formats", "SDL returned an unexpected source or invalid device/output format");
        cleanup();
        return false;
    }
    if (!fit_playback_period(source_period_frames(config.source_rate, info_.device.freq, info_.device_buffer_frames)) ||
        !consume_removal()) {
        cleanup();
        return false;
    }
    priming_ = config.prime_on_start;
    if (!priming_) {
        if (!SDL_ResumeAudioStreamDevice(stream_)) {
            fail_sdl("SDL_ResumeAudioStreamDevice");
            cleanup();
            return false;
        }
        paused_ = false;
    }
    if (!consume_removal()) {
        cleanup();
        return false;
    }
    state_ = State::ready;
    return true;
}

SdlAudioOutput::State SdlAudioOutput::state() noexcept {
    if (watching_) consume_removal();
    return state_;
}

const SdlAudioOutput::Error& SdlAudioOutput::error() noexcept {
    if (watching_) consume_removal();
    return error_;
}

bool SdlAudioOutput::require_stream(const char* operation) noexcept {
    if (!consume_removal()) return false;
    if (!stream_ || state_ == State::closed) {
        return fail(ErrorKind::invalid_state, operation, "An open nonfailed stream is required");
    }
    return true;
}

bool SdlAudioOutput::queued_frames(std::size_t& frames) noexcept {
    const int bytes = SDL_GetAudioStreamQueued(stream_);
    if (bytes < 0) return fail_sdl("SDL_GetAudioStreamQueued");
    const auto source_bytes = static_cast<std::size_t>(bytes);
    if (source_bytes % source_frame_bytes != 0) {
        return fail(ErrorKind::inconsistent_queue, "SDL_GetAudioStreamQueued", "Input byte count is not aligned to a four-byte source frame");
    }
    frames = source_bytes / source_frame_bytes;
    if (frames > info_.max_queued_source_frames) {
        return fail(ErrorKind::inconsistent_queue, "SDL_GetAudioStreamQueued", "Input occupancy exceeds the configured bound");
    }
    return true;
}

SdlAudioOutput::Queue SdlAudioOutput::query() noexcept {
    if (!require_stream("query")) return {};
    std::size_t queued = 0;
    if (!queued_frames(queued)) return {};
    const int available = SDL_GetAudioStreamAvailable(stream_);
    if (available < 0) {
        fail_sdl("SDL_GetAudioStreamAvailable");
        return {};
    }
    if (!consume_removal()) return {};
    return {true, queued, available, accepted_source_frames_, paused_};
}

bool SdlAudioOutput::fit_playback_period(std::uint64_t target) noexcept {
    if (max_source_block_frames_ == 0) return true;
    if (target > max_sdl_queue_frames - max_source_block_frames_) {
        return fail(ErrorKind::invalid_state, "fit playback period", "Device period and a whole source block exceed SDL's input byte limit");
    }
    // Keep room to cross the period boundary with an indivisible producer block.
    info_.max_queued_source_frames = std::max(info_.max_queued_source_frames,
        static_cast<std::size_t>(target) + max_source_block_frames_);
    return true;
}

bool SdlAudioOutput::live_playback_period(std::uint64_t& target) noexcept {
    // Migration can change the period without changing the logical handle or
    // rate. Query the pair with no stream lock held.
    SDL_AudioSpec device{};
    int period = 0;
    if (!SDL_GetAudioDeviceFormat(info_.logical_device, &device, &period)) {
        if (consume_removal()) fail_sdl("SDL_GetAudioDeviceFormat");
        return false;
    }
    if (!consume_removal()) return false;
    if (device.freq <= 0 || period <= 0) {
        return fail(ErrorKind::invalid_state, "validate live playback period", "SDL returned an invalid playback rate or period");
    }
    target = source_period_frames(info_.source.freq, device.freq, period);
    return fit_playback_period(target);
}

void SdlAudioOutput::maybe_resume_primed(std::size_t queued) noexcept {
    std::uint64_t target = 0;
    if (live_playback_period(target) && queued >= target) resume();
}

SdlAudioOutput::Submit SdlAudioOutput::try_submit(std::span<const std::int16_t> samples) noexcept {
    if (!require_stream("try_submit")) return Submit::error;
    if (state_ != State::ready) {
        fail(ErrorKind::invalid_state, "try_submit", "Input was finished; no further puts are permitted");
        return Submit::error;
    }
    const std::size_t frames = samples.size() / 2;
    const auto block_limit = max_source_block_frames_ ? max_source_block_frames_ : info_.max_queued_source_frames;
    if (samples.empty() || samples.size() % 2 || frames > block_limit) {
        fail(ErrorKind::invalid_argument, "try_submit", "Nonempty whole stereo frames fitting the configured block limit are required");
        return Submit::error;
    }
    if (frames > std::numeric_limits<std::uint64_t>::max() - accepted_source_frames_) {
        fail(ErrorKind::frame_counter_overflow, "try_submit", "Accepted source-frame counter would overflow");
        return Submit::error;
    }
    std::size_t queued = 0;
    if (!queued_frames(queued) || !consume_removal()) return Submit::error;
    if (max_source_block_frames_ && queued > info_.max_queued_source_frames - frames) {
        // Recheck the live period before backpressuring a producer after route or
        // format changes. The steady-state path with room needs no device call.
        std::uint64_t target = 0;
        if (!live_playback_period(target)) return Submit::error;
    }
    const auto max_queued_before_put = info_.max_queued_source_frames - frames;
    if (queued > max_queued_before_put) {
        const int available = SDL_GetAudioStreamAvailable(stream_);
        if (available < 0) {
            fail_sdl("SDL_GetAudioStreamAvailable");
            return Submit::error;
        }
        if (available > 0) {
            // Release only the startup pause so SDL can make room.
            if (!consume_removal() || (priming_ && !resume())) return Submit::error;
            return Submit::would_block;
        }
        // SDL can retain input until more arrives for resampling. Recheck after
        // sampling availability: the device may have made room in the meantime.
        if (!queued_frames(queued) || !consume_removal()) return Submit::error;
        if (queued > max_queued_before_put) {
            fail(ErrorKind::invalid_argument, "try_submit",
                 "Whole block cannot fit the queue bound while SDL needs more input to produce output");
            return Submit::error;
        }
    }
    // A single writer and asynchronous consumption make admission conservative.
    // The bound above also guarantees SDL's signed byte length cannot overflow.
    // SDL 3.4.2 can append a prefix before a later queue chunk allocation
    // fails. Exclude the consumer through discard with the recursive stream
    // lock. Device calls (including resume) must stay outside this lock.
    if (!SDL_LockAudioStream(stream_)) {
        fail_sdl("SDL_LockAudioStream");
        return Submit::error;
    }
    const bool copied = SDL_PutAudioStreamData(stream_, samples.data(), static_cast<int>(frames * source_frame_bytes));
    if (!copied) {
        fail_sdl("SDL_PutAudioStreamData");
        // Terminal abort: discard all pending input, including earlier puts.
        // SDL 3.4.2 clear cannot fail for a live, non-null stream.
        SDL_ClearAudioStream(stream_);
    }
    if (!SDL_UnlockAudioStream(stream_)) fail_sdl("SDL_UnlockAudioStream");
    if (!copied) return Submit::error;

    // Once copied, unlock or playback startup failure cannot return ownership
    // to the caller. Report acceptance and retain any failure for the owner.
    accepted_source_frames_ += frames;
    if (state_ == State::ready && priming_) maybe_resume_primed(queued + frames);
    return Submit::accepted;
}

bool SdlAudioOutput::pause() noexcept {
    if (!require_stream("pause")) return false;
    priming_ = false;
    if (!paused_) {
        if (!SDL_PauseAudioStreamDevice(stream_)) return fail_sdl("SDL_PauseAudioStreamDevice");
        paused_ = true;
    }
    return consume_removal();
}

bool SdlAudioOutput::resume() noexcept {
    if (!require_stream("resume")) return false;
    priming_ = false;
    if (paused_) {
        if (!SDL_ResumeAudioStreamDevice(stream_)) return fail_sdl("SDL_ResumeAudioStreamDevice");
        paused_ = false;
    }
    return consume_removal();
}

bool SdlAudioOutput::finish_input() noexcept {
    if (!require_stream("finish_input")) return false;
    if (state_ == State::draining || state_ == State::stream_drained) return true;
    if (!SDL_FlushAudioStream(stream_)) return fail_sdl("SDL_FlushAudioStream");
    state_ = State::draining;
    if (priming_) return resume();
    return consume_removal();
}

SdlAudioOutput::Drain SdlAudioOutput::poll_drain() noexcept {
    if (!require_stream("poll_drain")) return Drain::error;
    if (state_ != State::draining && state_ != State::stream_drained) {
        fail(ErrorKind::invalid_state, "poll_drain", "Finish input before polling stream drain");
        return Drain::error;
    }
    const Queue queue = query();
    if (!queue) return Drain::error;
    if (queue.queued_source_frames || queue.available_output_bytes) return Drain::pending;
    state_ = State::stream_drained;
    return Drain::stream_drained;
}

SdlAudioOutput::CloseResult SdlAudioOutput::close() noexcept {
    if (state_ == State::closed) return close_result_;
    if (watching_) consume_removal();
    const bool had_stream = stream_ != nullptr;
    const bool drained = state_ == State::stream_drained;
    cleanup();
    close_result_.disposition = !had_stream ? CloseDisposition::not_open :
        drained && error_.kind == ErrorKind::none ? CloseDisposition::stream_drained : CloseDisposition::aborted;
    close_result_.failed = error_.kind != ErrorKind::none;
    state_ = State::closed;
    return close_result_;
}
} // namespace isle::audio

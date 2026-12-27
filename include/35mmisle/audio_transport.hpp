#ifndef ISLE_AUDIO_TRANSPORT_HPP
#define ISLE_AUDIO_TRANSPORT_HPP

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_events.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace isle::audio {
// Original SDL-only leaf, not a Ship::Audio backend or producer/PCM-lease owner.
// The main-thread owner opens/closes the stream, destroys this object and pumps
// SDL events. Between open and close a single serialized borrower may service
// the stream on another thread (SDL's stream service APIs are thread-safe).
// Quiesce that borrower before close. Keep SDL alive and AUDIO_DEVICE_REMOVED
// enabled, with no global SDL event filter. Other event consumers may remove
// queued events: the watch observes them first. No second PCM queue exists.
//
// Accepted means SDL copied the whole block, not that a physical endpoint heard
// it. Queue counts are immutable-format source frames, never guest AI occupancy.
// Disconnect detection depends on SDL delivering its removal notification; SDL's
// zombie consumer, queue progress and stream drain cannot prove endpoint liveness.
class SdlAudioOutput final {
public:
    enum class State { closed, ready, draining, stream_drained, failed };
    enum class ErrorKind {
        none, invalid_argument, invalid_state, sdl_failure, unavailable_device,
        disconnected, inconsistent_queue, frame_counter_overflow
    };
    struct Error {
        ErrorKind kind = ErrorKind::none;
        std::array<char, 64> operation{};
        std::array<char, 512> message{};
    };
    struct Config {
        int source_rate = 0;
        std::size_t max_queued_source_frames = 0;
        // Zero follows SDL's system default, but loss of all playback endpoints
        // fails the run. Nonzero pins an enumerated physical ID without fallback.
        SDL_AudioDeviceID physical_device = 0;
        // Leave playback paused while accumulating one current device period.
        bool prime_on_start = false;
        // Nonzero limits each put to this many source frames and lets the queue
        // grow above its configured bound to fit one device period plus a put.
        std::size_t max_source_block_frames = 0;
    };
    struct Info {
        int sdl_version = 0;
        std::array<char, 64> driver{};
        std::array<char, 256> device_name{};
        SDL_AudioDeviceID physical_device = 0, logical_device = 0;
        // physical_device is the explicitly pinned ID, or zero for SDL-managed
        // default playback (not an inferred physical identity). logical_device
        // is the actual opened SDL handle and remains stable across migration.
        // Checked opening snapshots, not live migration telemetry. Source
        // remains native-endian S16 stereo; SDL owns output/device conversion.
        SDL_AudioSpec source{}, stream_output{}, device{};
        int device_buffer_frames = 0;
        // Effective source-frame admission limit, including any period growth.
        std::size_t max_queued_source_frames = 0;
    };
    struct Queue {
        // Counts are unavailable unless valid. Available is converted OUTPUT
        // bytes; it is not divided by the four-byte source frame size.
        bool valid = false;
        std::size_t queued_source_frames = 0;
        int available_output_bytes = 0;
        std::uint64_t accepted_source_frames = 0;
        bool paused = false;
        explicit operator bool() const noexcept { return valid; }
    };
    enum class Submit { accepted, would_block, error };
    enum class Drain { pending, stream_drained, error };
    enum class CloseDisposition { not_open, aborted, stream_drained };
    struct CloseResult {
        CloseDisposition disposition = CloseDisposition::not_open;
        bool failed = false;
    };

    SdlAudioOutput() = default;
    ~SdlAudioOutput();
    SdlAudioOutput(const SdlAudioOutput&) = delete;
    SdlAudioOutput& operator=(const SdlAudioOutput&) = delete;
    SdlAudioOutput(SdlAudioOutput&&) = delete;
    SdlAudioOutput& operator=(SdlAudioOutput&&) = delete;

    // A new run starts only after close; it resets that run's retained error.
    // Acquires/balances only its own SDL_INIT_AUDIO reference, never SDL_Quit.
    // Opens paused, verifies formats/identity, then resumes unless priming.
    bool open(Config config) noexcept;
    State state() noexcept;
    const Error& error() noexcept;
    const Info& info() const noexcept { return info_; }
    Queue query() noexcept;
    // Nonempty native-endian interleaved S16 stereo, accepted whole or not at all.
    // would_block means playback can consume queued output to make room.
    // Invalid blocks and blocks that cannot fit while SDL needs more input to
    // produce output fail with terminal invalid_argument.
    // An SDL put failure aborts all pending stream data, including earlier
    // accepted input. It cannot retract data already handed downstream.
    // Success copies synchronously in SDL; the caller may reuse its scratch.
    // No allocation or extra PCM copy is performed by this leaf per submission.
    Submit try_submit(std::span<const std::int16_t> samples) noexcept;
    // An explicit pause or resume takes over from automatic startup priming.
    bool pause() noexcept;
    bool resume() noexcept;
    // Checked flush exactly once after the last accepted input; no later puts.
    // Releases any automatic startup pause so even a short tail can drain.
    bool finish_input() noexcept;
    // Requires flush and BOTH input queued/output available == 0. Never steals
    // output with SDL_GetAudioStreamData. The owner supplies a monotonic deadline;
    // expiry is not completion. This is NOT downstream/hardware drain or hearing.
    Drain poll_drain() noexcept;
    // Idempotent quiescent cleanup. Anything but observed stream_drained is an
    // explicit abort/discard. DestroyAudioStream is void and auto-closes its
    // logical device; no fabricated checked close or second device close.
    // The first operational error survives cleanup until the next open run.
    CloseResult close() noexcept;

private:
    static bool SDLCALL watch(void* userdata, SDL_Event* event) noexcept;
    bool consume_removal() noexcept;
    bool require_stream(const char* operation) noexcept;
    bool queued_frames(std::size_t& frames) noexcept;
    bool fit_playback_period(std::uint64_t target) noexcept;
    bool live_playback_period(std::uint64_t& target) noexcept;
    void maybe_resume_primed(std::size_t queued) noexcept;
    bool fail(ErrorKind kind, const char* operation, const char* message) noexcept;
    bool fail_sdl(const char* operation) noexcept;
    void cleanup() noexcept;

    SDL_AudioStream* stream_ = nullptr;
    State state_ = State::closed;
    Error error_{};
    Info info_{};
    std::size_t max_source_block_frames_ = 0;
    std::uint64_t accepted_source_frames_ = 0;
    bool owns_audio_ = false, watching_ = false, paused_ = false, priming_ = false;
    CloseResult close_result_{};
    // The watch touches only these atomics, never owner state/stream/producer.
    std::atomic<SDL_AudioDeviceID> watched_physical_{0}, watched_logical_{0};
    std::atomic<bool> removed_{false}, default_removal_pending_{false};
};
} // namespace isle::audio
#endif

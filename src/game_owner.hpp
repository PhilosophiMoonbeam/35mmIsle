#ifndef ISLE_GAME_OWNER_HPP
#define ISLE_GAME_OWNER_HPP

#include "application_runtime.hpp"
#include "game_host.hpp"
#include "game_run_report.hpp"
#include <array>
#include <filesystem>
#include <memory>
#include <optional>

namespace isle::game_owner {
struct EpochResult {
    bool successful = false;
    bool reset_requested = false;
    bool disconnect_requested = false;
    std::array<char,512> message{};
};
struct Diagnostics {
    // Immutable strings outlive Owner; a null run_id leaves observation disabled.
    const char* version = nullptr;
    const char* revision = nullptr;
    const char* run_id = nullptr;
};

// Main owns this handle and the borrowed Host. One persistent ordinary thread
// constructs, runs and destroys every GAME owner, including across native reset.
// Immutable Snapshot/Catalog outlive this object. The current Host outlives its
// actual epoch retirement and finish(); main continues service() during native
// waits and shutdown. No Runtime, Input, Station or Session reference crosses
// this interface.
class Owner final {
public:
    Owner(const rom::Snapshot&, const menu::Catalog&, application::RuntimeConfig,
          std::filesystem::path station_directory, game_run_report::Purpose, Diagnostics);
    ~Owner();
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;

    // Main-only; clear the prior diagnostic generation before attempting even
    // a Host creation that never reaches epoch admission.
    void begin_host_acquisition(std::uint64_t application_epoch) noexcept;
    bool start_epoch(game_host::Host&, const std::filesystem::path& profile,
                     std::uint64_t application_epoch) noexcept;
    // Actual SDL/main operations and bounded requests; never dispatches GAME.
    void service() noexcept;
    void request_stop() noexcept;
    bool epoch_retired() const noexcept;
    EpochResult result() const noexcept;
    // Observe actual Host shutdown. Only an admitted GAME epoch contributes to
    // the terminal recorder and requires presentation cancellation and audio drain.
    void observe_host_shutdown(std::optional<std::uint64_t> admitted_epoch, const game_host::Shutdown&,
                               bool cancel_present_succeeded = false) noexcept;
    // Keeps main requests serviceable until actual GAME retirement, then wakes
    // and joins the persistent owner. Must run before destroying the last Host.
    void finish() noexcept;
    // No live summary: null until the worker is joined and all admitted Host
    // epochs have supplied actual shutdown receipts (also null when disabled).
    const game_run_report::Recorder* terminal_evidence() const noexcept;
    // Main-only first-failure observation, including startup/Host closure errors.
    // Disabled diagnostics are a no-op. No profile or Source state is inspected.
    void diagnostic_failure(const char*) noexcept;
    // Bounded private text; remains readable after finish()/Host destruction.
    const char* diagnostic_report() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace isle::game_owner
#endif

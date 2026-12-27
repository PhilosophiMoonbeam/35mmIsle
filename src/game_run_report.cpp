#include "game_run_report.hpp"
#if defined(__linux__)
#include "linux_file_size_guard.hpp"
#endif

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <new>
#include <string_view>
#include <utility>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace isle::game_run_report {
namespace {
using application::EntryIntent;
constexpr std::size_t maximum_report_bytes = 256 * 1024 * 1024;

bool same_entry(const EntryIntent& a, const EntryIntent& b) noexcept {
    return a.serial == b.serial && a.operation == b.operation && a.argument == b.argument;
}
bool same_row(const FrameIdentity& a, const FrameIdentity& b) noexcept {
    return a.application_epoch == b.application_epoch && same_entry(a.entry, b.entry) && a.row == b.row;
}
bool valid_entry(const EntryIntent& entry) noexcept {
    return entry.serial && entry.operation >= ISLE_APPLICATION_ENTRY_BOOT &&
        entry.operation <= ISLE_APPLICATION_ENTRY_PRINTER_DIAGNOSTIC;
}
void remember(const char*& destination, const char* message) noexcept {
    if (!destination) destination = message;
}
void count(std::uint64_t& value, const char*& failure) noexcept {
    if (value == std::numeric_limits<std::uint64_t>::max())
        remember(failure, "evidence counter exhausted");
    else ++value;
}
bool terminals_balance(std::uint64_t issued, std::uint64_t a, std::uint64_t b,
                       std::uint64_t c = 0, std::uint64_t d = 0) noexcept {
    return a <= issued && b <= issued - a && c <= issued - a - b && d == issued - a - b - c;
}

bool gtl_draws_balance(const host::ClockStats& stats) noexcept {
    return terminals_balance(stats.draws_offered, stats.submissions, stats.draws_abandoned) &&
        stats.submissions == stats.terminals &&
        terminals_balance(stats.terminals, stats.draws_completed, stats.draws_failed, stats.draws_cancelled);
}

// Only bounded live slots retain tokens. The numeric owner discriminator may
// be compared post-join without using a pointer to the now-destroyed Service.
struct InputIssuance {
    std::uintptr_t owner = 0;
    std::uint64_t generation = 0, serial = 0;
    bool accept(const game_input::Service* service, std::uint64_t next_generation,
                std::uint64_t next_serial, std::uint64_t& epoch_generation) noexcept {
        const auto identity = reinterpret_cast<std::uintptr_t>(service);
        if (!service || (owner && owner != identity) || next_serial <= serial ||
            (epoch_generation ? next_generation != epoch_generation : next_generation <= generation))
            return false;
        owner = identity;
        epoch_generation = generation = next_generation;
        serial = next_serial;
        return true;
    }
};
struct SerialSequence {
    std::uint64_t count = 0, first = 0, last = 0, discriminator = 0;
    void append(std::uint64_t serial) noexcept {
        if (!count) first = serial;
        ++count;
        last = serial;
        // An ordered scalar discriminator, not a collision-free token ledger.
        discriminator = (discriminator ^ serial) * 1099511628211ull;
    }
    friend bool operator==(const SerialSequence&, const SerialSequence&) = default;
};
struct DisplayPrefix {
    std::uint64_t count = 0, last = 0;
    bool append(std::uint64_t offer, std::uint64_t& global_last) noexcept {
        if (!offer || offer - 1 != global_last) return false;
        last = global_last = offer;
        ++count;
        return true;
    }
    friend bool operator==(const DisplayPrefix&, const DisplayPrefix&) = default;
};
struct GameLeases {
    std::uint64_t generation = 0;
    std::uint64_t requests_accepted = 0, requests_acknowledged = 0, requests_cancelled = 0;
    std::uint64_t reads_accepted = 0, reads_completed = 0, reads_cancelled = 0;
    SerialSequence sent{}, returned{};
    std::uint64_t acquired = 0, discarded = 0, withdrawn_serial = 0;
    DisplayPrefix offered{};
    std::uint64_t released = 0;

    bool balanced() const noexcept {
        return terminals_balance(requests_accepted, requests_acknowledged, requests_cancelled) &&
            terminals_balance(reads_accepted, reads_completed, reads_cancelled) &&
            terminals_balance(sent.count, acquired, discarded, withdrawn_serial != 0) &&
            offered.count == released;
    }
};
struct MainLeases {
    std::uint64_t generation = 0;
    SerialSequence taken{}, published{};
    std::uint64_t withdrawn_serial = 0;
    std::uint64_t queued = 0, copied = 0, declined = 0;
    DisplayPrefix handled{};

    bool balanced() const noexcept {
        return terminals_balance(taken.count, published.count, withdrawn_serial != 0) &&
            terminals_balance(handled.count, copied, declined) && queued == copied;
    }
};
enum class ReadStage { empty, accepted, sent, acquired, cancelled_sent };
struct GameLiveLeases {
    std::uint64_t epoch = 0;
    GameLeases totals{};
    std::array<game_input::RequestToken, 2> requests{};
    game_input::ReadToken read{};
    ReadStage read_stage = ReadStage::empty;
    bool input_cancelled = false;
    std::uint64_t display = 0;

    void clear_read() noexcept {
        read = {};
        read_stage = ReadStage::empty;
    }
    bool closed() const noexcept { return !requests[0] && !requests[1] && !read && !display; }
};
struct MainLiveLeases {
    std::uint64_t epoch = 0;
    MainLeases totals{};
    game_input::ReadToken read{};
    std::uint64_t queued_display = 0;

    bool closed() const noexcept { return !read && !queued_display; }
};
template<class Live>
struct LeasePartition {
    Live live{};
    InputIssuance input{};
    std::uint64_t last_closed_epoch = 0, last_display = 0;
    const char* failure = nullptr;

    // Lease producers may observe an epoch before its first frame. Their IDs
    // cannot register a shutdown obligation or advance the actual join barrier.
    Live* observe(std::uint64_t epoch) noexcept {
        if (!epoch || epoch <= last_closed_epoch || (live.epoch && live.epoch != epoch)) {
            remember(failure, "lease observation outside its live application epoch");
            return nullptr;
        }
        live.epoch = epoch;
        return &live;
    }
    template<class Totals>
    void close(std::uint64_t epoch, Totals& totals) noexcept {
        last_closed_epoch = epoch;
        if (live.epoch && live.epoch != epoch) {
            remember(failure, "lease epoch did not match actual closure");
        } else {
            totals = live.totals;
            if (!live.closed() || !totals.balanced())
                remember(failure, "live or unbalanced leases at actual epoch closure");
        }
        live = {};
    }
    bool balanced() const noexcept { return !failure && !live.epoch; }
};
const char* purpose_name(Purpose purpose) noexcept {
    switch (purpose) {
    case Purpose::campaign: return "campaign";
    case Purpose::cold_boot: return "cold-boot";
    default: return "disabled";
    }
}
const char* operation_name(IsleApplicationEntryOperation operation) noexcept {
    switch (operation) {
    case ISLE_APPLICATION_ENTRY_BOOT: return "Boot";
    case ISLE_APPLICATION_ENTRY_TITLE: return "Title";
    case ISLE_APPLICATION_ENTRY_NAME: return "Name";
    case ISLE_APPLICATION_ENTRY_BEACH: return "Beach";
    case ISLE_APPLICATION_ENTRY_TUNNEL: return "Tunnel";
    case ISLE_APPLICATION_ENTRY_VOLCANO: return "Volcano";
    case ISLE_APPLICATION_ENTRY_RIVER: return "River";
    case ISLE_APPLICATION_ENTRY_CAVE: return "Cave";
    case ISLE_APPLICATION_ENTRY_VALLEY: return "Valley";
    case ISLE_APPLICATION_ENTRY_RAINBOW: return "Rainbow";
    case ISLE_APPLICATION_ENTRY_CAMERA_CHECK: return "CameraCheck";
    case ISLE_APPLICATION_ENTRY_OAKS_LAB: return "OaksLab";
    case ISLE_APPLICATION_ENTRY_ALBUM: return "Album";
    case ISLE_APPLICATION_ENTRY_REPORT: return "Report";
    case ISLE_APPLICATION_ENTRY_PHOTO_CHECK: return "PhotoCheck";
    case ISLE_APPLICATION_ENTRY_GALLERY: return "Gallery";
    case ISLE_APPLICATION_ENTRY_END_LEVEL_8: return "EndLevel8";
    case ISLE_APPLICATION_ENTRY_CREDITS: return "Credits";
    case ISLE_APPLICATION_ENTRY_PRINTER_DIAGNOSTIC: return "PrinterDiagnostic";
    }
    return "invalid";
}
const char* load_name(save::GameLoadState state) noexcept {
    switch (state) {
    case save::GameLoadState::ready: return "ready";
    case save::GameLoadState::initialized_missing: return "initialized_missing";
    case save::GameLoadState::recovery_required: return "recovery_required";
    case save::GameLoadState::conflict: return "conflict";
    case save::GameLoadState::io_error: return "io_error";
    case save::GameLoadState::invalid_state: return "invalid_state";
    }
    return "invalid";
}
struct SaveFacts {
    bool available = false, fields_valid = false, mew = false;
    std::uint64_t generation = 0;
    unsigned gear_mask = 0, sign_mask = 0, ordinary_count = 0, non_mew_count = 0;
};
SaveFacts save_facts(const save::GameSnapshot& snapshot) noexcept {
    SaveFacts result;
    if (!snapshot) return result;
    result.available = true;
    result.generation = snapshot.generation();
    result.fields_valid = bool(snapshot.image());
    constexpr unsigned flags[] = {0, 1, 2, 5};
    for (unsigned i = 0; i != 4; ++i) {
        const auto value = snapshot.player_flag(flags[i]);
        result.fields_valid = result.fields_valid && bool(value);
        if (value && value.value) result.gear_mask |= 1u << i;
    }
    // Presence is the public canonical photo sentinel, not a score predicate.
    for (std::size_t slot = 0; slot != save::game_report_count; ++slot) {
        const auto value = snapshot.photo_present(save::PhotoSet::report, slot);
        result.fields_valid = result.fields_valid && bool(value);
        if (!value || !value.value) continue;
        if (slot < 63) ++result.ordinary_count;
        if (slot < 62) ++result.non_mew_count;
        if (slot == 62) result.mew = true;
        if (slot >= 63) result.sign_mask |= 1u << (slot - 63);
    }
    return result;
}
bool terminal(const SaveFacts& facts) noexcept {
    return facts.available && facts.fields_valid && facts.generation && facts.gear_mask == 15 &&
        facts.sign_mask == 63 && facts.mew;
}
struct BootFacts {
    bool available = false, fresh = false, ready_image = false;
    save::GameLoadState state = save::GameLoadState::io_error;
    save::LoadState store_state = save::LoadState::recovery_required;
    std::uint64_t generation = 0;
    std::size_t bytes = 0;
    bool orphan_temporary = false;
    save::StoreError error{};
    std::array<save::SlotResult, 2> slots{};
};
BootFacts boot_facts(const application::BootLoadPublication& publication) noexcept {
    BootFacts facts;
    facts.available = true;
    facts.state = publication.state;
    facts.store_state = publication.load.state;
    facts.orphan_temporary = publication.load.orphan_temporary;
    facts.error = publication.load.error;
    facts.slots = publication.load.slots;
    facts.generation = publication.load.snapshot.generation();
    facts.bytes = publication.load.snapshot.image().bytes().size();
    facts.fresh = publication.state == save::GameLoadState::initialized_missing &&
        publication.load.state == save::LoadState::missing && !publication.load.snapshot &&
        !facts.orphan_temporary && !facts.error;
    for (const auto& slot : facts.slots)
        facts.fresh = facts.fresh && slot.state == save::SlotState::missing &&
            !slot.generation && !slot.error;
    facts.ready_image = publication.state == save::GameLoadState::ready &&
        publication.load.state == save::LoadState::ready && bool(publication.load.snapshot) &&
        facts.generation && facts.bytes == save::image_bytes && !facts.error && !facts.orphan_temporary;
    return facts;
}

#if defined(_WIN32)
using Handle = HANDLE;
const Handle bad_handle = INVALID_HANDLE_VALUE;
#else
using Handle = int;
constexpr Handle bad_handle = -1;
#endif
void close_handle(Handle handle) noexcept {
    if (handle == bad_handle) return;
#if defined(_WIN32)
    CloseHandle(handle);
#else
    ::close(handle);
#endif
}
bool checked_close(Handle& handle) noexcept {
    const auto old = std::exchange(handle, bad_handle);
    if (old == bad_handle) return false;
#if defined(_WIN32)
    return CloseHandle(old) != 0;
#else
    return ::close(old) == 0;
#endif
}
bool write_bytes(Handle handle, const void* data, std::size_t size) noexcept {
    const auto transfer = [=]() noexcept {
        auto* bytes = static_cast<const std::byte*>(data);
        auto remaining = size;
        while (remaining) {
#if defined(_WIN32)
            DWORD written = 0;
            if (!WriteFile(handle, bytes, static_cast<DWORD>(remaining), &written, nullptr)) return EIO;
#else
            const auto written = ::write(handle, bytes, remaining);
            if (written < 0) { if (errno == EINTR) continue; return errno; }
#endif
            if (!written) return EIO;
            bytes += written;
            remaining -= written;
        }
        return 0;
    };
#if defined(__linux__)
    return detail::guard_file_size_write([&]() noexcept {
        const auto offset = lseek(handle, 0, SEEK_CUR);
        if (offset < 0) return errno;
        return detail::file_size_limit_error(static_cast<std::uintmax_t>(offset) + size);
    }, transfer) == 0;
#else
    return transfer() == 0;
#endif
}
bool flush_file(Handle handle) noexcept {
#if defined(_WIN32)
    return FlushFileBuffers(handle) != 0;
#else
    return fsync(handle) == 0;
#endif
}
// Like Snap Station, pin the selected directory and exclusively create private
// regular outputs. This is local cooperative filesystem custody, not an OS seal.
struct Output {
    Handle directory = bad_handle;
    std::array<Handle, 3> files{bad_handle, bad_handle, bad_handle};
    std::filesystem::path path;
    ~Output() {
        for (auto file : files) close_handle(file);
        close_handle(directory);
    }
    bool acquire(const std::filesystem::path& requested) {
        path = requested;
        // A trailing separator makes POSIX follow a directory symlink before
        // O_NOFOLLOW checks the final component. Preserve roots, not separators.
        while (path.has_relative_path() && path.filename().empty())
            path = path.parent_path();
#if defined(_WIN32)
        directory = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        return directory != bad_handle && GetFileInformationByHandle(directory, &info) &&
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
        directory = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        return directory != bad_handle;
#endif
    }
    bool absent(const char* name) const {
#if defined(_WIN32)
        const auto attributes = GetFileAttributesW((path / name).c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) return false;
        return GetLastError() == ERROR_FILE_NOT_FOUND;
#else
        struct stat info{};
        return fstatat(directory, name, &info, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
#endif
    }
    bool create(unsigned index, const char* name) {
#if defined(_WIN32)
        files[index] = CreateFileW((path / name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (files[index] == bad_handle) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        return GetFileType(files[index]) == FILE_TYPE_DISK &&
            GetFileInformationByHandle(files[index], &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
#else
        files[index] = openat(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (files[index] == bad_handle) return false;
        struct stat info{};
        return fstat(files[index], &info) == 0 && S_ISREG(info.st_mode);
#endif
    }
    bool finish(unsigned index) noexcept {
        return flush_file(files[index]) && checked_close(files[index]);
    }
    bool finish_directory() noexcept {
#if defined(_WIN32)
        return true; // Win32 file flush acknowledgement, not Linux directory fsync.
#else
        return fsync(directory) == 0;
#endif
    }
};
struct Json {
    Handle file;
    std::array<char, 8192> buffer{};
    std::size_t used = 0, total = 0;
    bool good = true;
    bool flush() noexcept {
        if (good && used) good = write_bytes(file, buffer.data(), used);
        used = 0;
        return good;
    }
    void text(std::string_view value) noexcept {
        if (!good || value.size() > maximum_report_bytes - total) { good = false; return; }
        total += value.size();
        while (good && !value.empty()) {
            const auto size = std::min(value.size(), buffer.size() - used);
            std::memcpy(buffer.data() + used, value.data(), size);
            used += size;
            value.remove_prefix(size);
            if (used == buffer.size()) flush();
        }
    }
    void number(std::uint64_t value) noexcept {
        std::array<char, 32> digits{};
        const auto result = std::to_chars(digits.data(), digits.data() + digits.size(), value);
        if (result.ec != std::errc{}) { good = false; return; }
        text({digits.data(), static_cast<std::size_t>(result.ptr - digits.data())});
    }
    void signed_number(std::int32_t value) noexcept {
        std::array<char, 32> digits{};
        const auto result = std::to_chars(digits.data(), digits.data() + digits.size(), value);
        if (result.ec != std::errc{}) { good = false; return; }
        text({digits.data(), static_cast<std::size_t>(result.ptr - digits.data())});
    }
    void boolean(bool value) noexcept { text(value ? "true" : "false"); }
    void string(const char* value) noexcept {
        if (!value) { text("null"); return; }
        text("\"");
        for (; *value; ++value) {
            if (*value == '"' || *value == '\\') text("\\");
            const char c = *value;
            if (static_cast<unsigned char>(c) < 32) { text("?"); continue; }
            text({&c, 1});
        }
        text("\"");
    }
    void field(const char* name, std::uint64_t value) noexcept { text(name); number(value); }
    void flag(const char* name, bool value) noexcept { text(name); boolean(value); }
};
void emit_gtl(Json& json, const std::optional<GtlRetirement>& snapshot) noexcept {
    constexpr GtlRetirement unobserved{};
    const auto& gtl = snapshot ? *snapshot : unobserved;
    const auto& stats = gtl.stats;
    json.flag(",\"GTL\":{\"observed\":", snapshot.has_value());
    json.flag(",\"stopped\":", gtl.stopped);
    json.flag(",\"failed\":", gtl.failed);
    json.field(",\"offered\":", stats.draws_offered);
    json.field(",\"accepted\":", stats.submissions);
    json.field(",\"abandoned\":", stats.draws_abandoned);
    json.field(",\"drained\":", stats.terminals);
    json.field(",\"completed\":", stats.draws_completed);
    json.field(",\"failed_draws\":", stats.draws_failed);
    json.field(",\"cancelled\":", stats.draws_cancelled);
    json.text("}");
}
void emit_save(Json& json, const SaveFacts& facts) noexcept {
    json.flag("{\"available\":", facts.available);
    json.flag(",\"fields_valid\":", facts.fields_valid);
    json.field(",\"generation\":", facts.generation);
    json.field(",\"gear_flags_0_1_2_5_mask\":", facts.gear_mask);
    json.field(",\"sign_slots_63_68_mask\":", facts.sign_mask);
    json.flag(",\"mew_slot_62\":", facts.mew);
    json.field(",\"ordinary_slots_0_62_count\":", facts.ordinary_count);
    json.field(",\"non_mew_slots_0_61_count\":", facts.non_mew_count);
    json.flag(",\"terminal_inventory\":", terminal(facts));
    json.text("}");
}
void emit_boot(Json& json, const BootFacts& facts) noexcept {
    json.flag("{\"available\":", facts.available);
    json.text(",\"game_load_state\":"); json.string(load_name(facts.state));
    json.field(",\"store_load_state\":", static_cast<unsigned>(facts.store_state));
    json.flag(",\"genuine_initialized_missing\":", facts.fresh);
    json.flag(",\"ready_with_own_canonical_image\":", facts.ready_image);
    json.field(",\"generation\":", facts.generation);
    json.field(",\"bytes\":", facts.bytes);
    json.flag(",\"orphan_temporary\":", facts.orphan_temporary);
    json.field(",\"store_error\":", static_cast<unsigned>(facts.error.code));
    json.field(",\"store_error_phase\":", static_cast<unsigned>(facts.error.phase));
    json.field(",\"native_error\":", facts.error.native_error);
    json.text(",\"slots\":[");
    for (std::size_t i = 0; i != facts.slots.size(); ++i) {
        if (i) json.text(",");
        const auto& slot = facts.slots[i];
        json.field("{\"state\":", static_cast<unsigned>(slot.state));
        json.field(",\"generation\":", slot.generation);
        json.field(",\"error\":", static_cast<unsigned>(slot.error.code));
        json.field(",\"error_phase\":", static_cast<unsigned>(slot.error.phase));
        json.field(",\"native_error\":", slot.error.native_error);
        json.text("}");
    }
    json.text("]}");
}
} // namespace
const char* entry_name(IsleApplicationEntryOperation operation) noexcept { return operation_name(operation); }
const char* save_load_name(save::GameLoadState state) noexcept { return load_name(state); }

struct Recorder::Impl {
    struct GameRow {
        FrameIdentity identity{};
        std::uint64_t frames = 0, first_frame = 0, last_frame = 0;
        bool retired = false;
        std::int32_t result = 0;
        SaveFacts save{};
        BootFacts boot{};
    };
    struct MainRow {
        FrameIdentity identity{};
        bool used = false;
        std::uint64_t queued = 0, completed = 0, declined = 0, cancelled = 0;
        std::uint64_t replaced = 0, dropped = 0, failed = 0;
        std::uint64_t first_offer = 0, last_offer = 0, last_queued_frame = 0;
        std::uint64_t first_completed_frame = 0, last_completed_frame = 0;
    };
    struct GameEpoch {
        std::uint64_t id = 0;
        bool observed_retirement = false, has_entry = false;
        EpochRetirement retirement{};
        std::uint64_t last_generation = 0, publications = 0;
        GameLeases leases{};
    };
    struct MainEpoch {
        std::uint64_t id = 0;
        bool shutdown_observed = false, cancel_succeeded = false;
        game_host::Shutdown shutdown{};
        MainLeases leases{};
    };
    // The element types provide their own defaults. Avoid aggregate
    // initialization of these large arrays, which exhausts the MSVC heap.
    struct GamePartition {
        std::array<GameRow, boundary_capacity> rows;
        std::array<GameEpoch, boundary_capacity> epochs;
        std::size_t row_count = 0, epoch_count = 0;
        LeasePartition<GameLiveLeases> leases{};
        std::uint64_t last_unrecorded_epoch = 0;
        const char* failure = nullptr;
        save::GameSnapshot latest_save{};
        std::uint32_t latest_save_row = no_row, latest_boot_row = no_row;
        application::BootLoadPublication latest_boot{};
        std::uint64_t publications = 0;
        std::uint32_t first_durable_mew_row = no_row;
        std::uint64_t first_durable_mew_generation = 0;
    } game;
    struct MainPartition {
        std::array<MainRow, boundary_capacity> rows;
        std::array<MainEpoch, boundary_capacity> epochs;
        std::size_t high_row = 0, epoch_count = 0;
        LeasePartition<MainLiveLeases> leases{};
        std::uint64_t overflow_epoch = 0;
        bool overflow_shutdown = false, overflow_missing_shutdown = false;
        const char* failure = nullptr;
        FrameIdentity pending{};
        bool has_pending = false, pending_credit_eligible = false;
        std::uint64_t pending_offer = 0, last_offer = 0;
        std::uint64_t idle = 0, uncorrelated_completed = 0, failed_cancel = 0;
    } main;
    Purpose purpose;
    bool worker_joined = false;
    explicit Impl(Purpose selected) noexcept : purpose(selected) {}

    GameEpoch* game_epoch(std::uint64_t id) noexcept {
        if (game.epoch_count && game.epochs[game.epoch_count - 1].id == id)
            return &game.epochs[game.epoch_count - 1];
        if (!id || (game.epoch_count && id <= game.epochs[game.epoch_count - 1].id)) {
            remember(game.failure, "GAME epoch order invalid"); return nullptr;
        }
        if (game.epoch_count == boundary_capacity) {
            game.last_unrecorded_epoch = std::max(game.last_unrecorded_epoch, id);
            remember(game.failure, "GAME epoch capacity exhausted"); return nullptr;
        }
        auto& epoch = game.epochs[game.epoch_count++]; epoch.id = id;
        // A new application epoch cannot inherit a previous profile's payload.
        game.latest_save = {};
        game.latest_boot = {};
        game.latest_save_row = no_row;
        game.latest_boot_row = no_row;
        return &epoch;
    }
    MainEpoch* main_epoch(std::uint64_t id) noexcept {
        if (main.epoch_count && main.epochs[main.epoch_count - 1].id == id)
            return &main.epochs[main.epoch_count - 1];
        if (!id || (main.epoch_count && id <= main.epochs[main.epoch_count - 1].id)) {
            remember(main.failure, "Host epoch order invalid"); return nullptr;
        }
        if (main.epoch_count == boundary_capacity) {
            if (id != main.overflow_epoch) {
                if (main.overflow_epoch && !main.overflow_shutdown)
                    main.overflow_missing_shutdown = true;
                if (id < main.overflow_epoch) main.overflow_missing_shutdown = true;
                main.overflow_epoch = std::max(main.overflow_epoch, id);
                main.overflow_shutdown = false;
            }
            remember(main.failure, "Host epoch capacity exhausted"); return nullptr;
        }
        auto& epoch = main.epochs[main.epoch_count++]; epoch.id = id;
        return &epoch;
    }
    GameRow* game_row(std::uint64_t epoch_id, const EntryIntent& entry) noexcept {
        auto* epoch = game_epoch(epoch_id);
        if (!epoch || !valid_entry(entry)) {
            remember(game.failure, "GAME entry identity invalid"); return nullptr;
        }
        if (epoch->observed_retirement) {
            remember(game.failure, "GAME entry after epoch retirement"); return nullptr;
        }
        if (game.row_count) {
            auto& previous = game.rows[game.row_count - 1];
            if (previous.identity.application_epoch == epoch_id) {
                if (same_entry(previous.identity.entry, entry)) return &previous;
                if (entry.serial <= previous.identity.entry.serial || !previous.retired) {
                    remember(game.failure, "GAME entry order or retirement missing");
                    // Still retain the new boundary: failed evidence never controls GAME.
                }
            }
        }
        if (game.row_count == boundary_capacity) {
            remember(game.failure, "GAME boundary capacity exhausted"); return nullptr;
        }
        epoch->has_entry = true;
        const auto index = static_cast<std::uint32_t>(game.row_count++);
        auto& row = game.rows[index];
        row.identity = {epoch_id, entry, 0, index};
        return &row;
    }
    bool readable() const noexcept {
        if (!worker_joined) return false;
        // Exhaustion declines detail, not the real postclosure output barrier.
        // Multiple unclosed overflow epochs cannot be reconciled exactly and
        // therefore keep output unavailable rather than infer their closure.
        if (main.overflow_missing_shutdown || (main.overflow_epoch && !main.overflow_shutdown) ||
            (game.last_unrecorded_epoch && (main.overflow_epoch < game.last_unrecorded_epoch || !main.overflow_shutdown)))
            return false;
        for (std::size_t i = 0; i != main.epoch_count; ++i)
            if (!main.epochs[i].shutdown_observed) return false;
        std::size_t host = 0;
        for (std::size_t i = 0; i != game.epoch_count; ++i) {
            while (host < main.epoch_count && main.epochs[host].id < game.epochs[i].id) ++host;
            if (host == main.epoch_count || main.epochs[host].id != game.epochs[i].id ||
                !main.epochs[host].shutdown_observed) return false;
        }
        return true;
    }
    struct Summary {
        bool evidence_valid = true, component_closure = true, lease_balance = true, gtl_lease_balance = true;
        bool native = false;
        bool fresh_boot = false, loaded_boot = false, initial_title = false, name = false, oak = false;
        bool continued_oak = false, terminal_save = false, credits = false, active_final_title = false;
        unsigned course_mask = 0;
        std::uint64_t epoch = 0, final_title_completed = 0;
        std::uint32_t boot_row = no_row, credits_row = no_row, title_row = no_row;
        const char* failure = nullptr;
    };
    Summary analyse() const noexcept {
        Summary summary;
        summary.evidence_valid = !game.failure && !main.failure;
        summary.failure = game.failure ? game.failure : main.failure;
        auto invalidate = [&](const char* message) {
            summary.evidence_valid = false; remember(summary.failure, message);
        };
        summary.lease_balance = game.leases.balanced() && main.leases.balanced() && !main.has_pending &&
            !game.last_unrecorded_epoch && !main.overflow_epoch &&
            game.epoch_count == main.epoch_count && game.leases.last_display == main.leases.last_display &&
            (!main.leases.input.owner || game.leases.input.owner == main.leases.input.owner);
        summary.gtl_lease_balance = !game.last_unrecorded_epoch;
        if (!game.epoch_count || game.epoch_count != main.epoch_count) summary.component_closure = false;
        for (std::size_t i = 0; i != game.epoch_count; ++i) {
            const auto& epoch = game.epochs[i];
            const auto& end = epoch.retirement;
            if (!epoch.observed_retirement || !end.successful || !end.runtime_retired || !end.input_stopped ||
                !end.audio_drained || !end.driver_retired) summary.component_closure = false;
            if (end.gtl) {
                const auto& gtl = *end.gtl;
                if (!end.runtime_retired || !gtl.stopped || !gtl_draws_balance(gtl.stats))
                    summary.gtl_lease_balance = false;
                // A failed terminal can be fully accounted for without proving native success.
                if (!gtl.stopped || gtl.failed || gtl.stats.draws_failed) summary.component_closure = false;
            } else {
                // Closing during initial controller acquisition can drain Audio
                // successfully without starting Input or binding a Runtime clock.
                const bool startup_close = !end.input_stopped && !epoch.leases.generation &&
                    !end.reset_requested && !end.disconnect_requested && end.audio_drained && end.driver_retired;
                if (!epoch.observed_retirement || end.runtime_retired || epoch.has_entry ||
                    epoch.leases.offered.count || (end.successful && !startup_close))
                    summary.gtl_lease_balance = false;
                summary.component_closure = false;
            }
            if (i >= main.epoch_count || main.epochs[i].id != epoch.id) {
                summary.component_closure = false;
                summary.lease_balance = false;
                continue;
            }
            const auto& host = main.epochs[i];
            const auto& source = epoch.leases;
            const auto& sink = host.leases;
            if (!epoch.observed_retirement || !host.shutdown_observed ||
                source.sent != sink.taken || source.returned != sink.published ||
                source.withdrawn_serial != sink.withdrawn_serial ||
                (source.sent.count && (source.generation != sink.generation ||
                    game.leases.input.owner != main.leases.input.owner)) ||
                source.offered != sink.handled)
                summary.lease_balance = false;
            if (!host.shutdown_observed || !host.cancel_succeeded || !host.shutdown.owners_released ||
                host.shutdown.failed || host.shutdown.audio != audio::SdlAudioOutput::CloseDisposition::stream_drained)
                summary.component_closure = false;
        }
        if (main.has_pending) summary.component_closure = false;
        for (std::size_t i = 0; i != main.high_row; ++i) {
            const auto& host = main.rows[i];
            if (!host.used) continue;
            if (!terminals_balance(host.queued, host.completed, host.cancelled, host.replaced, host.dropped))
                summary.lease_balance = false;
            if (i >= game.row_count || !same_row(host.identity, game.rows[i].identity)) {
                summary.lease_balance = false;
                invalidate("GAME/Host row identity mismatch"); continue;
            }
            const auto& row = game.rows[i];
            if (!row.frames || host.last_queued_frame > row.last_frame ||
                host.identity.frame_ordinal < row.first_frame || host.queued > row.frames) {
                summary.lease_balance = false;
                invalidate("Host frame correlation outside GAME row");
            }
        }
        if (!summary.lease_balance) {
            const auto* failure = game.leases.failure ? game.leases.failure : main.leases.failure;
            invalidate(failure ? failure : "GAME/Host lease accounting does not reconcile");
        }
        if (!summary.gtl_lease_balance) invalidate("GTL draw lease accounting does not reconcile");
        // Qualification is local to the terminal epoch. Earlier/reset epochs
        // remain explicit diagnostics; their masks/results cannot fill its gaps.
        if (game.epoch_count) summary.epoch = game.epochs[game.epoch_count - 1].id;
        if (main.epoch_count) summary.epoch = std::max(summary.epoch, main.epochs[main.epoch_count - 1].id);
        summary.epoch = std::max(summary.epoch, std::max(game.last_unrecorded_epoch, main.overflow_epoch));
        if (game.row_count) {
            unsigned stage = 0;
            std::uint32_t terminal_row = no_row;
            for (std::size_t i = 0; i != game.row_count; ++i) {
                const auto& row = game.rows[i];
                if (row.identity.application_epoch != summary.epoch) continue;
                const auto& entry = row.identity.entry;
                const auto& host = main.rows[i];
                const bool shown = host.used && host.completed && same_row(host.identity, row.identity);
                const bool retired_shown = row.retired && shown;
                if (stage == 0) {
                    if (entry.operation == ISLE_APPLICATION_ENTRY_BOOT && retired_shown && row.result == 0) {
                        summary.fresh_boot = row.boot.fresh;
                        summary.loaded_boot = row.boot.ready_image;
                        summary.boot_row = static_cast<std::uint32_t>(i);
                        stage = 1;
                    } else stage = 99;
                } else if (stage == 1) {
                    if (entry.operation == ISLE_APPLICATION_ENTRY_TITLE && entry.argument == 8 && retired_shown &&
                        row.result == (purpose == Purpose::cold_boot ? 11 : 0)) {
                        summary.initial_title = true; stage = 2;
                    } else stage = 99;
                } else if (stage == 2) {
                    if (purpose == Purpose::cold_boot) {
                        if (entry.operation == ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument == 11 && shown)
                            summary.continued_oak = true;
                        stage = 3;
                    } else if (entry.operation == ISLE_APPLICATION_ENTRY_NAME && entry.argument == 0 &&
                        retired_shown && row.result == 11) {
                        summary.name = true; stage = 3;
                    } else stage = 99;
                } else if (stage == 3 && purpose == Purpose::campaign) {
                    if (entry.operation == ISLE_APPLICATION_ENTRY_OAKS_LAB && entry.argument == 11 &&
                        retired_shown) {
                        summary.oak = true; stage = 4;
                    } else stage = 99;
                }
                if (stage != 4 && purpose == Purpose::campaign) continue;
                if (retired_shown && entry.operation >= ISLE_APPLICATION_ENTRY_BEACH &&
                    entry.operation <= ISLE_APPLICATION_ENTRY_RAINBOW) {
                    const auto course = static_cast<unsigned>(entry.operation - ISLE_APPLICATION_ENTRY_BEACH);
                    if (entry.argument == course && (row.result == 9 || row.result == 13))
                        summary.course_mask |= 1u << course;
                }
                if (row.save.available) {
                    summary.terminal_save = terminal(row.save);
                    terminal_row = static_cast<std::uint32_t>(i);
                }
                if (retired_shown && entry.operation == ISLE_APPLICATION_ENTRY_CREDITS && entry.argument == 18 &&
                    row.result == 8 && summary.terminal_save && terminal_row != no_row && terminal_row < i) {
                    summary.credits = true;
                    summary.credits_row = static_cast<std::uint32_t>(i);
                }
                if (i + 1 == game.row_count && entry.operation == ISLE_APPLICATION_ENTRY_TITLE && entry.argument == 8 &&
                    !row.retired && summary.credits && summary.credits_row < i) {
                    summary.active_final_title = true;
                    summary.title_row = static_cast<std::uint32_t>(i);
                    summary.final_title_completed = shown ? host.completed : 0;
                }
            }
        }
        bool terminal_epoch_closed = false;
        if (game.epoch_count && game.epochs[game.epoch_count - 1].id == summary.epoch) {
            const auto& end = game.epochs[game.epoch_count - 1].retirement;
            terminal_epoch_closed = !end.reset_requested && !end.disconnect_requested;
        }
        const bool save_matches_terminal_epoch = game.latest_save_row != no_row &&
            game.rows[game.latest_save_row].identity.application_epoch == summary.epoch &&
            terminal(save_facts(game.latest_save));
        const bool boot_matches_terminal_epoch = game.latest_boot_row != no_row &&
            game.rows[game.latest_boot_row].identity.application_epoch == summary.epoch;
        summary.native = summary.evidence_valid && summary.component_closure && terminal_epoch_closed &&
            (purpose == Purpose::campaign ?
                summary.fresh_boot && summary.initial_title && summary.name && summary.oak &&
                summary.course_mask == 127 && summary.terminal_save && save_matches_terminal_epoch && summary.credits &&
                summary.active_final_title && summary.final_title_completed >= 120 :
                purpose == Purpose::cold_boot && summary.loaded_boot && boot_matches_terminal_epoch &&
                summary.initial_title && summary.continued_oak);
        if (!summary.failure && !summary.component_closure) summary.failure = "actual component closure incomplete";
        if (!summary.failure && !summary.native) summary.failure = "requested native boundary predicate incomplete";
        return summary;
    }
};

Recorder::Recorder(Purpose purpose) {
    if (purpose != Purpose::disabled) impl_ = std::make_unique<Impl>(purpose);
}
Recorder::~Recorder() = default;
FrameIdentity Recorder::game_frame(std::uint64_t epoch, const EntryIntent& entry, std::uint64_t ordinal) noexcept {
    FrameIdentity identity{epoch, entry, ordinal, no_row};
    if (!impl_) return identity;
    auto& state = *impl_;
    auto* row = state.game_row(epoch, entry);
    if (!row) return identity;
    if (!ordinal || row->retired || (row->frames && ordinal <= row->last_frame)) {
        remember(state.game.failure, "GAME completed frame ordinal invalid"); return identity;
    }
    if (!row->frames) row->first_frame = ordinal;
    row->last_frame = ordinal;
    count(row->frames, state.game.failure);
    identity.row = row->identity.row;
    return identity;
}
void Recorder::game_retired(std::uint64_t epoch, const application::SceneRetirementView& view) noexcept {
    if (!impl_) return;
    auto& state = *impl_;
    if (!view.entry) { remember(state.game.failure, "retirement omitted entry identity"); return; }
    auto* row = state.game_row(epoch, *view.entry);
    if (!row) return;
    if (row->retired) { remember(state.game.failure, "duplicate entry retirement"); return; }
    row->retired = true;
    row->result = view.source_result;
    if (view.published_save) {
        row->save = save_facts(view.published_save);
        auto& evidence = state.game;
        auto& epoch_evidence = evidence.epochs[evidence.epoch_count - 1];
        const bool valid_publication = view.entry->operation == ISLE_APPLICATION_ENTRY_OAKS_LAB &&
            row->save.fields_valid && row->save.generation && row->save.generation > epoch_evidence.last_generation;
        if (!valid_publication)
            remember(evidence.failure, "retired Save publication generation or origin invalid");
        epoch_evidence.last_generation = row->save.generation;
        count(epoch_evidence.publications, evidence.failure);
        count(evidence.publications, evidence.failure);
        evidence.latest_save = view.published_save;
        evidence.latest_save_row = row->identity.row;
        if (valid_publication && row->save.mew && evidence.first_durable_mew_row == no_row) {
            evidence.first_durable_mew_row = row->identity.row;
            evidence.first_durable_mew_generation = row->save.generation;
        }
    }
    if (view.boot_load) {
        row->boot = boot_facts(*view.boot_load);
        if (view.entry->operation != ISLE_APPLICATION_ENTRY_BOOT)
            remember(state.game.failure, "Boot publication on non-Boot retirement");
        state.game.latest_boot = *view.boot_load;
        state.game.latest_boot_row = row->identity.row;
    }
}
void Recorder::game_input_lease(std::uint64_t epoch, game_input::LeaseEvent event) noexcept {
    if (!impl_) return;
    auto& leases = impl_->game.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    auto& totals = live->totals;
    using game_input::LeaseAction;
    switch (event.action) {
    case LeaseAction::request_accepted:
        for (auto& slot : live->requests) {
            if (slot) continue;
            if (!live->input_cancelled &&
                leases.input.accept(event.owner, event.generation, event.serial, totals.generation)) {
                slot = {event.owner, event.generation, event.serial};
                ++totals.requests_accepted;
                return;
            }
            break;
        }
        break;
    case LeaseAction::request_acknowledged:
    case LeaseAction::request_cancelled: {
        const game_input::RequestToken token{event.owner, event.generation, event.serial};
        for (auto& slot : live->requests) {
            if (!slot || token != slot) continue;
            if (event.action == LeaseAction::request_acknowledged) {
                if (live->input_cancelled) break;
                ++totals.requests_acknowledged;
            } else {
                live->input_cancelled = true;
                ++totals.requests_cancelled;
            }
            slot = {};
            return;
        }
        break;
    }
    case LeaseAction::read_accepted:
        if (!live->input_cancelled && live->read_stage == ReadStage::empty &&
            leases.input.accept(event.owner, event.generation, event.serial, totals.generation)) {
            live->read = {event.owner, event.generation, event.serial};
            live->read_stage = ReadStage::accepted;
            ++totals.reads_accepted;
            return;
        }
        break;
    case LeaseAction::read_completed:
    case LeaseAction::read_cancelled: {
        const game_input::ReadToken token{event.owner, event.generation, event.serial};
        if (!live->read || token != live->read || live->read_stage == ReadStage::cancelled_sent) break;
        if (event.action == LeaseAction::read_completed) {
            if (live->input_cancelled || live->read_stage != ReadStage::acquired) break;
            live->clear_read();
            ++totals.reads_completed;
        } else {
            live->input_cancelled = true;
            if (live->read_stage == ReadStage::sent) live->read_stage = ReadStage::cancelled_sent;
            else live->clear_read();
            ++totals.reads_cancelled;
        }
        return;
    }
    }
    remember(leases.failure, "invalid GAME Input ticket issuance or terminal identity");
}
void Recorder::game_input_transfer(std::uint64_t epoch, GameTransfer action, game_input::ReadToken token) noexcept {
    if (!impl_) return;
    auto& leases = impl_->game.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    auto& totals = live->totals;
    if (live->read && token == live->read) {
        switch (action) {
        case GameTransfer::sent:
            if (live->input_cancelled || live->read_stage != ReadStage::accepted) break;
            live->read_stage = ReadStage::sent;
            totals.sent.append(token.serial);
            return;
        case GameTransfer::acquired:
            if (live->input_cancelled || live->read_stage != ReadStage::sent) break;
            live->read_stage = ReadStage::acquired;
            totals.returned.append(token.serial);
            ++totals.acquired;
            return;
        case GameTransfer::discarded:
            if (live->read_stage != ReadStage::cancelled_sent) break;
            totals.returned.append(token.serial);
            ++totals.discarded;
            live->clear_read();
            return;
        case GameTransfer::withdrawn:
            if (live->read_stage != ReadStage::cancelled_sent) break;
            totals.withdrawn_serial = token.serial;
            live->clear_read();
            return;
        }
    }
    remember(leases.failure, "invalid GAME Input transfer stage or identity");
}
void Recorder::game_display_offered(std::uint64_t epoch, std::uint64_t offer) noexcept {
    if (!impl_) return;
    auto& leases = impl_->game.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    if (live->display || !live->totals.offered.append(offer, leases.last_display)) {
        remember(leases.failure, "invalid GAME Display offer order or overlapping borrow"); return;
    }
    live->display = offer;
}
void Recorder::game_display_released(std::uint64_t epoch, std::uint64_t offer) noexcept {
    if (!impl_) return;
    auto& leases = impl_->game.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    if (!offer || offer != live->display) {
        remember(leases.failure, "GAME Display release did not match its live offer"); return;
    }
    live->display = 0;
    ++live->totals.released;
}
void Recorder::game_epoch_retired(const EpochRetirement& retirement) noexcept {
    if (!impl_) return;
    auto& game = impl_->game;
    auto* epoch = impl_->game_epoch(retirement.application_epoch);
    if (!epoch) {
        remember(game.leases.failure, "GAME lease closure epoch unavailable"); return;
    }
    if (epoch->observed_retirement) {
        remember(game.failure, "duplicate GAME epoch retirement");
        remember(game.leases.failure, "duplicate GAME epoch retirement"); return;
    }
    epoch->observed_retirement = true;
    epoch->retirement = retirement;
    game.leases.close(epoch->id, epoch->leases);
}
void Recorder::main_input_transfer(std::uint64_t epoch, MainTransfer action, game_input::ReadToken token) noexcept {
    if (!impl_) return;
    auto& leases = impl_->main.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    auto& totals = live->totals;
    switch (action) {
    case MainTransfer::taken:
        if (live->read || totals.withdrawn_serial ||
            !leases.input.accept(token.owner, token.generation, token.serial, totals.generation)) break;
        live->read = token;
        totals.taken.append(token.serial);
        return;
    case MainTransfer::published:
    case MainTransfer::withdrawn:
        if (!live->read || token != live->read) break;
        if (action == MainTransfer::published) totals.published.append(token.serial);
        else totals.withdrawn_serial = token.serial;
        live->read = {};
        return;
    }
    remember(leases.failure, "invalid main Input transfer stage or identity");
}
void Recorder::main_queued(const FrameIdentity& identity, std::uint64_t offer) noexcept {
    if (!impl_) return;
    auto& state = *impl_;
    auto& main = state.main;
    auto* live = main.leases.observe(identity.application_epoch);
    if (live) {
        if (live->queued_display || !offer || offer - 1 != main.leases.last_display)
            remember(main.leases.failure, "Host queue success outside the next Display borrow");
        else live->queued_display = offer;
    }
    if (main.has_pending) {
        if (main.pending.application_epoch != identity.application_epoch)
            remember(main.leases.failure, "Host replaced a prior epoch pending identity");
        count(main.rows[main.pending.row].replaced, main.failure);
        main.has_pending = false;
    }
    if (!state.main_epoch(identity.application_epoch) || identity.row >= boundary_capacity ||
        !valid_entry(identity.entry) || !identity.frame_ordinal || !offer || offer <= main.last_offer) {
        remember(main.leases.failure, "queued Host frame identity or offer order invalid");
        remember(main.failure, "queued Host frame identity or offer order invalid"); return;
    }
    if (main.epochs[main.epoch_count - 1].shutdown_observed) {
        remember(main.leases.failure, "queued frame after Host shutdown");
        remember(main.failure, "queued frame after Host shutdown"); return;
    }
    main.last_offer = offer;
    auto& row = main.rows[identity.row];
    main.high_row = std::max(main.high_row, std::size_t(identity.row) + 1);
    if (!row.used) { row.used = true; row.identity = identity; row.first_offer = offer; }
    else if (!same_row(row.identity, identity) || identity.frame_ordinal <= row.last_queued_frame) {
        remember(main.leases.failure, "Host row collision or repeated frame ordinal");
        remember(main.failure, "Host row collision or repeated frame ordinal"); return;
    }
    row.last_queued_frame = identity.frame_ordinal;
    row.last_offer = offer;
    count(row.queued, main.failure);
    if (live) ++live->totals.queued;
    main.pending = identity;
    main.pending_offer = offer;
    main.pending_credit_eligible = true;
    main.has_pending = true;
}
void Recorder::main_display_handled(std::uint64_t epoch, std::uint64_t offer, bool copied) noexcept {
    if (!impl_) return;
    auto& leases = impl_->main.leases;
    auto* live = leases.observe(epoch);
    if (!live) return;
    auto& totals = live->totals;
    if (!totals.handled.append(offer, leases.last_display)) {
        remember(leases.failure, "main Display handling was not globally contiguous"); return;
    }
    if (copied ? live->queued_display != offer : live->queued_display != 0)
        remember(leases.failure, "main Display handling disagrees with actual Host queue success");
    if (live->queued_display == offer) live->queued_display = 0;
    if (copied) ++totals.copied;
    else ++totals.declined;
}
void Recorder::main_presented(game_host::Present result, bool still_pending) noexcept {
    if (!impl_) return;
    auto& main = impl_->main;
    if (!main.has_pending) {
        if (result == game_host::Present::completed) {
            count(main.uncorrelated_completed, main.failure);
            remember(main.leases.failure, "Host completion without queued identity");
            remember(main.failure, "Host completion without queued identity");
        } else if (result == game_host::Present::failed)
            remember(main.failure, "Host presentation failed without queued identity");
        else if (result == game_host::Present::idle) count(main.idle, main.failure);
        if (still_pending) {
            remember(main.leases.failure, "Host pending without queued identity");
            remember(main.failure, "Host pending without queued identity");
        }
        return;
    }
    auto& row = main.rows[main.pending.row];
    switch (result) {
    case game_host::Present::completed:
        if (main.pending_credit_eligible) {
            count(row.completed, main.failure);
            if (!row.first_completed_frame) row.first_completed_frame = main.pending.frame_ordinal;
            row.last_completed_frame = main.pending.frame_ordinal;
        } else count(row.dropped, main.failure);
        main.has_pending = false;
        if (still_pending) {
            remember(main.leases.failure, "completed Host presentation still pending");
            remember(main.failure, "completed Host presentation still pending");
        }
        return;
    case game_host::Present::declined:
        count(row.declined, main.failure); break;
    case game_host::Present::failed:
        count(row.failed, main.failure);
        main.pending_credit_eligible = false;
        remember(main.failure, "Host presentation failed"); break;
    case game_host::Present::idle:
        count(main.idle, main.failure); break;
    }
    if (!still_pending) {
        count(row.dropped, main.failure);
        main.has_pending = false;
    }
}
void Recorder::main_cancelled(bool succeeded) noexcept {
    if (!impl_) return;
    auto& main = impl_->main;
    if (!succeeded) {
        count(main.failed_cancel, main.failure);
        remember(main.failure, "Host presentation cancellation failed"); return;
    }
    if (main.has_pending) {
        count(main.rows[main.pending.row].cancelled, main.failure);
        main.has_pending = false;
    }
}
void Recorder::main_host_shutdown(std::uint64_t epoch_id, bool cancel_succeeded,
                                  const game_host::Shutdown& shutdown) noexcept {
    if (!impl_) return;
    auto& main = impl_->main;
    if (main.has_pending && main.pending.application_epoch != epoch_id)
        remember(main.leases.failure, "Host shutdown cannot cancel a different epoch's pending identity");
    else main_cancelled(cancel_succeeded);
    auto* epoch = impl_->main_epoch(epoch_id);
    if (!epoch) {
        remember(main.leases.failure, "Host lease closure epoch unavailable");
        if (main.overflow_epoch == epoch_id) main.overflow_shutdown = true;
        return;
    }
    if (epoch->shutdown_observed) {
        remember(main.failure, "duplicate Host epoch shutdown");
        remember(main.leases.failure, "duplicate Host epoch shutdown"); return;
    }
    epoch->shutdown_observed = true;
    epoch->cancel_succeeded = cancel_succeeded;
    epoch->shutdown = shutdown;
    main.leases.close(epoch_id, epoch->leases);
}
void Recorder::joined() noexcept { if (impl_) impl_->worker_joined = true; }
bool Recorder::readable() const noexcept { return impl_ && impl_->readable(); }
bool Recorder::native_complete() const noexcept { return readable() && impl_->analyse().native; }
const char* Recorder::message() const noexcept {
    if (!impl_) return "terminal evidence disabled";
    if (!readable()) return "terminal evidence unavailable before GAME join and all Host shutdown observations";
    const auto summary = impl_->analyse();
    return summary.failure ? summary.failure : "native boundary complete; independent pixels and external custody still required";
}

bool Recorder::write(const std::filesystem::path& directory, std::array<char, 512>& error) const noexcept {
    error.fill(0);
    auto fail = [&](const char* message) {
        std::snprintf(error.data(), error.size(), "%s", message); return false;
    };
    if (!readable()) return fail(message());
    try {
        const auto& state = *impl_;
        const auto summary = state.analyse();
        Output output;
        if (!output.acquire(directory)) return fail("cannot acquire existing non-symlink terminal output directory");
        constexpr const char* names[] = {"report.json", "terminal-save.bin", "boot-load.bin"};
        // Refuse all reserved destinations, even if this run lacks their payload.
        for (const auto* name : names)
            if (!output.absent(name)) return fail("terminal output destination already exists or cannot be examined");
        const bool save_matches_epoch = state.game.latest_save_row != no_row &&
            state.game.rows[state.game.latest_save_row].identity.application_epoch == summary.epoch;
        const bool boot_matches_epoch = state.game.latest_boot_row != no_row &&
            state.game.rows[state.game.latest_boot_row].identity.application_epoch == summary.epoch;
        const auto save_bytes = save_matches_epoch ? state.game.latest_save.image().bytes() : std::span<const std::byte>{};
        const auto boot_bytes = boot_matches_epoch ? state.game.latest_boot.load.snapshot.image().bytes() : std::span<const std::byte>{};
        if ((!save_bytes.empty() && save_bytes.size() != save::image_bytes) ||
            (!boot_bytes.empty() && boot_bytes.size() != save::image_bytes))
            return fail("immutable canonical terminal payload extent invalid");
        // Reserve the report first; it remains empty on a binary-output failure.
        // Never remove partial evidence or overwrite an existing destination.
        if (!output.create(0, names[0])) return fail("cannot exclusively create terminal report");
        if (!save_bytes.empty() && (!output.create(1, names[1]) ||
            !write_bytes(output.files[1], save_bytes.data(), save_bytes.size()) || !output.finish(1)))
            return fail("cannot publish whole immutable terminal Save image");
        if (!boot_bytes.empty() && (!output.create(2, names[2]) ||
            !write_bytes(output.files[2], boot_bytes.data(), boot_bytes.size()) || !output.finish(2)))
            return fail("cannot publish whole immutable completed Boot load image");
        Json json{output.files[0]};
        json.text("{\n\"schema\":\"35mmisle.shipping-terminal.v3\",\n\"purpose\":");
        json.string(purpose_name(state.purpose));
        json.flag(",\n\"native_boundary_complete\":", summary.native);
        json.flag(",\n\"evidence_valid\":", summary.evidence_valid);
        json.text(",\n\"failure\":"); json.string(summary.failure);
        json.text(",\n\"provenance\":{\"path\":\"shipping GameOwner passive observation\","
            "\"scene_inputs\":\"copied EntryIntent and actual completed retirement result only\","
            "\"presentation_credit\":\"actual Host Present::completed on original pending epoch/entry/frame/offer\","
            "\"lease_inputs\":\"bounded GAME Input tickets/transfers, main Input transfers, and actual Display borrow outcomes; not presentation credit\","
            "\"save_inputs\":\"owning immutable retired Oak publications; not an exhaustive every-ACK ledger\","
            "\"boot_inputs\":\"owning initialization output copied only at completed Boot retirement\","
            "\"controller_feedback\":false,\"live_profile_reads\":false,\"automatic_stop\":false},"
            "\n\"external_requirements\":{\"independent_public_pixels\":true,"
            "\"temporal_Mew_acquisition_and_40_to_61_ordinary_before_63\":\"not proved natively; public pixels required\","
            "\"first_durable_Mew_publication_is_acquisition\":false,"
            "\"cold_boot_visible_progress_full_profile_and_byte_equality\":\"external review required\","
            "\"OS_wait_ECHILD_EOF_sealed_FD_lease_whole_tree_and_Parent_closure\":\"not observed natively\"},");
        json.flag("\n\"closure\":{\"worker_join_observed\":", state.worker_joined);
        json.flag(",\"all_admitted_Host_shutdowns_observed\":", state.readable());
        json.flag(",\"actual_component_closure\":", summary.component_closure);
        json.flag(",\"GAME_Host_lease_balance\":", summary.lease_balance);
        json.flag(",\"pending_identity_remains\":", state.main.has_pending);
        json.flag(",\"GTL_draw_lease_balance\":", summary.gtl_lease_balance);
        json.text("},\n\"predicate\":{");
        json.field("\"terminal_epoch\":", summary.epoch);
        json.flag(",\"fresh_completed_Boot\":", summary.fresh_boot);
        json.flag(",\"completed_Boot_ready_with_own_image\":", summary.loaded_boot);
        json.flag(",\"matching_initial_Title_result\":", summary.initial_title);
        json.flag(",\"matching_Name0_result11\":", summary.name);
        json.flag(",\"matching_first_completed_Oak11\":", summary.oak);
        json.flag(",\"continued_Oak11_presented\":", summary.continued_oak);
        json.field(",\"naturally_retired_presented_course_mask\":", summary.course_mask);
        json.flag(",\"terminal_immutable_inventory\":", summary.terminal_save);
        json.flag(",\"presented_Credits18_retired_result8_after_terminal_Save\":", summary.credits);
        json.flag(",\"later_correlated_active_final_Title8\":", summary.active_final_title);
        json.field(",\"final_Title_actual_completed_presentations\":", summary.final_title_completed);
        json.field(",\"required_final_Title_presentations\":", 120);
        json.field(",\"boot_row\":", summary.boot_row);
        json.field(",\"credits_row\":", summary.credits_row);
        json.field(",\"final_Title_row\":", summary.title_row);
        json.text("},\n\"publications\":{");
        json.field("\"retired_Save_publications\":", state.game.publications);
        json.text(",\"generation_policy\":\"nonzero strictly increasing observed generations within each application epoch; gaps allowed\"");
        json.field(",\"latest_Save_row\":", state.game.latest_save_row);
        json.field(",\"terminal_Save_epoch\":", save_matches_epoch ? summary.epoch : 0);
        json.field(",\"terminal_Save_generation\":", save_matches_epoch ? state.game.latest_save.generation() : 0);
        json.field(",\"terminal_Save_bytes\":", save_bytes.size());
        json.field(",\"latest_Boot_row\":", state.game.latest_boot_row);
        json.field(",\"Boot_load_epoch\":", boot_matches_epoch ? summary.epoch : 0);
        json.field(",\"Boot_load_generation\":", boot_matches_epoch ? state.game.latest_boot.load.snapshot.generation() : 0);
        json.field(",\"Boot_load_bytes\":", boot_bytes.size());
        json.field(",\"first_durable_Mew_publication_row\":", state.game.first_durable_mew_row);
        json.field(",\"first_durable_Mew_publication_generation\":", state.game.first_durable_mew_generation);
        json.text("},\n\"bounds\":{");
        json.field("\"boundary_capacity\":", boundary_capacity);
        json.field(",\"maximum_report_bytes\":", maximum_report_bytes);
        json.field(",\"GAME_rows\":", state.game.row_count);
        json.field(",\"GAME_epochs\":", state.game.epoch_count);
        json.field(",\"Host_epochs\":", state.main.epoch_count);
        json.field(",\"last_unrecorded_GAME_epoch\":", state.game.last_unrecorded_epoch);
        json.field(",\"overflow_Host_epoch\":", state.main.overflow_epoch);
        json.flag(",\"overflow_Host_shutdown_observed\":", state.main.overflow_shutdown);
        json.flag(",\"unreconciled_overflow_Host_shutdowns\":", state.main.overflow_missing_shutdown);
        json.text(",\"GAME_failure\":"); json.string(state.game.failure);
        json.text(",\"Host_failure\":"); json.string(state.main.failure);
        json.text(",\"GAME_lease_failure\":"); json.string(state.game.leases.failure);
        json.text(",\"Host_lease_failure\":"); json.string(state.main.leases.failure);
        json.text("},\n\"pending\":{");
        json.flag("\"retained\":", state.main.has_pending);
        json.flag(",\"credit_eligible\":", state.main.has_pending && state.main.pending_credit_eligible);
        json.field(",\"row\":", state.main.pending.row);
        json.field(",\"epoch\":", state.main.pending.application_epoch);
        json.field(",\"entry_serial\":", state.main.pending.entry.serial);
        json.field(",\"frame_ordinal\":", state.main.pending.frame_ordinal);
        json.field(",\"offer_serial\":", state.main.pending_offer);
        json.field(",\"idle_results\":", state.main.idle);
        json.field(",\"uncorrelated_completions\":", state.main.uncorrelated_completed);
        json.field(",\"failed_cancellations\":", state.main.failed_cancel);
        json.text("},\n\"epochs\":[");
        for (std::size_t i = 0; i != state.game.epoch_count; ++i) {
            if (i) json.text(",");
            const auto& epoch = state.game.epochs[i];
            const auto& end = epoch.retirement;
            json.field("\n{\"epoch\":", epoch.id);
            json.flag(",\"GAME_retirement_observed\":", epoch.observed_retirement);
            json.flag(",\"successful\":", end.successful);
            json.flag(",\"reset_requested\":", end.reset_requested);
            json.flag(",\"disconnect_requested\":", end.disconnect_requested);
            json.flag(",\"Runtime_retired\":", end.runtime_retired);
            json.flag(",\"Input_stopped\":", end.input_stopped);
            json.flag(",\"Audio_drained\":", end.audio_drained);
            json.flag(",\"Driver_retired\":", end.driver_retired);
            json.field(",\"retired_Save_publications\":", epoch.publications);
            json.field(",\"last_observed_generation\":", epoch.last_generation);
            const auto& game_live = state.game.leases.live;
            const auto& game = game_live.epoch == epoch.id ? game_live.totals : epoch.leases;
            json.field(",\"Input_requests_accepted\":", game.requests_accepted);
            json.field(",\"Input_requests_acknowledged\":", game.requests_acknowledged);
            json.field(",\"Input_requests_cancelled\":", game.requests_cancelled);
            json.field(",\"Input_reads_accepted\":", game.reads_accepted);
            json.field(",\"Input_reads_completed\":", game.reads_completed);
            json.field(",\"Input_reads_cancelled\":", game.reads_cancelled);
            json.field(",\"GAME_transfers_sent\":", game.sent.count);
            json.field(",\"GAME_transfers_acquired\":", game.acquired);
            json.field(",\"GAME_transfers_discarded\":", game.discarded);
            json.field(",\"GAME_transfers_withdrawn\":", game.withdrawn_serial != 0);
            json.field(",\"Display_offers\":", game.offered.count);
            json.field(",\"Display_releases\":", game.released);
            emit_gtl(json, end.gtl);
            json.text("}");
        }
        json.text("\n],\n\"Host_epochs\":[");
        for (std::size_t i = 0; i != state.main.epoch_count; ++i) {
            if (i) json.text(",");
            const auto& epoch = state.main.epochs[i];
            json.field("\n{\"epoch\":", epoch.id);
            json.flag(",\"shutdown_observed\":", epoch.shutdown_observed);
            json.flag(",\"cancel_present_succeeded\":", epoch.cancel_succeeded);
            json.flag(",\"owners_released\":", epoch.shutdown.owners_released);
            json.flag(",\"failed\":", epoch.shutdown.failed);
            json.field(",\"audio_close_disposition\":", static_cast<unsigned>(epoch.shutdown.audio));
            const auto& main = epoch.leases;
            json.field(",\"main_transfers_taken\":", main.taken.count);
            json.field(",\"main_transfers_published\":", main.published.count);
            json.field(",\"main_transfers_withdrawn\":", main.withdrawn_serial != 0);
            json.field(",\"Display_handled\":", main.handled.count);
            json.field(",\"Display_copied\":", main.copied);
            json.field(",\"Display_declined\":", main.declined);
            json.text("}");
        }
        json.text("\n],\n\"rows\":[");
        for (std::size_t i = 0; i != state.game.row_count; ++i) {
            if (i) json.text(",");
            const auto& row = state.game.rows[i];
            const auto& host = state.main.rows[i];
            json.field("\n{\"row\":", i);
            json.field(",\"epoch\":", row.identity.application_epoch);
            json.field(",\"entry_serial\":", row.identity.entry.serial);
            json.text(",\"operation\":"); json.string(operation_name(row.identity.entry.operation));
            json.field(",\"operation_code\":", static_cast<unsigned>(row.identity.entry.operation));
            json.field(",\"argument\":", row.identity.entry.argument);
            json.field(",\"GAME_completed_frames\":", row.frames);
            json.field(",\"first_frame_ordinal\":", row.first_frame);
            json.field(",\"last_frame_ordinal\":", row.last_frame);
            json.flag(",\"completed_retirement_observed\":", row.retired);
            json.text(",\"source_result\":");
            if (row.retired) json.signed_number(row.result); else json.text("null");
            json.text(",\"retired_Save_publication\":"); emit_save(json, row.save);
            json.text(",\"completed_Boot_publication\":"); emit_boot(json, row.boot);
            json.flag(",\"Host_row_observed\":", host.used);
            json.flag(",\"Host_row_identity_matches\":", !host.used || same_row(host.identity, row.identity));
            json.field(",\"queued\":", host.queued);
            json.field(",\"actual_completed_presentations\":", host.completed);
            json.field(",\"declined_attempts\":", host.declined);
            json.field(",\"cancelled_pending\":", host.cancelled);
            json.field(",\"replaced_pending\":", host.replaced);
            json.field(",\"dropped_without_completion\":", host.dropped);
            json.field(",\"failed_attempts\":", host.failed);
            json.field(",\"first_offer_serial\":", host.first_offer);
            json.field(",\"last_offer_serial\":", host.last_offer);
            json.field(",\"last_queued_frame_ordinal\":", host.last_queued_frame);
            json.field(",\"first_completed_frame_ordinal\":", host.first_completed_frame);
            json.field(",\"last_completed_frame_ordinal\":", host.last_completed_frame);
            json.text("}");
        }
        json.text("\n]\n}\n");
        if (!json.flush() || !output.finish(0) || !output.finish_directory())
            return fail("bounded terminal report write/flush/close failed; partial outputs retained");
        return true;
    } catch (...) {
        return fail("terminal output allocation/path acquisition failed; partial outputs retained");
    }
}
} // namespace isle::game_run_report

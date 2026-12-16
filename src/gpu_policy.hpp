#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace isle::gpu {

using Uuid = std::array<std::uint8_t, 16>;
struct Pin {
    Uuid device{};
    std::optional<Uuid> driver;
    bool operator==(const Pin&) const = default;
};
struct Pci {
    std::uint32_t domain = 0, bus = 0, device = 0, function = 0;
    bool operator==(const Pci&) const = default;
};
struct Luid {
    std::array<std::uint8_t, 8> bytes{};
    std::uint32_t node_mask = 0;
    bool operator==(const Luid&) const = default;
};
struct Drm {
    std::uint32_t major = 0, minor = 0;
    bool operator==(const Drm&) const = default;
};
struct Identity {
    std::optional<Uuid> device_uuid, driver_uuid;
    std::optional<Pci> pci;
    std::optional<Luid> luid;
    std::optional<Drm> drm;
};

enum class Kind { discrete, integrated, cpu, virtual_gpu, other };
struct Request {
    bool require_cpu = false;
    std::optional<Pin> pin;
    std::optional<std::int32_t> ordinal;
    bool ordinal_malformed = false, platform_override = false, prefer_visible_order = false,
         performance_hint = false;
    std::optional<Pci> preferred_pci;
};
struct Candidate {
    Identity identity;
    Kind kind = Kind::other;
    std::uint32_t instance_api = 0, physical_api = 0;
    bool graphics_compute = false, storage8_extension = false, storage16_extension = false,
         storage8_feature = false, storage16_feature = false;
};
enum class Reason { automatic, platform_preference, performance_hint, cpu_required, exact_pin,
                    legacy_ordinal, software_fallback };
enum class SelectionError { none, conflict, invalid_ordinal, pin_missing, pin_ambiguous,
                            incompatible, no_cpu, no_device };
struct Selection {
    std::optional<std::size_t> index;
    Reason reason = Reason::automatic;
    SelectionError error = SelectionError::none;
    std::size_t visible_discrete = 0, rejected_discrete_api = 0, rejected_discrete_queue = 0,
                rejected_discrete_storage8 = 0, rejected_discrete_storage16 = 0;
    bool ordinal_ignored = false, preference_unmet = false, tie_unresolved = false;
};

Selection select(const Request&, std::span<const Candidate>) noexcept;
const char* kind_name(Kind) noexcept;
const char* reason_name(Reason) noexcept;
const char* selection_error_name(SelectionError) noexcept;
std::optional<Pin> parse_pin(std::string_view) noexcept;
std::optional<Pin> parse_pin(std::wstring_view) noexcept;
// Capture inherited intent before platform advice. Publish once, before starting owners;
// standalone owners lazily publish the inherited default if no launch has done so.
Request capture_launch(bool require_cpu, std::optional<Pin> pin);
void freeze_launch(Request);
// A scoped CPU requirement adds to, but never rewrites, the frozen request.
Request request_for(bool require_cpu);

struct VulkanReceipt {
    Identity identity;
    Kind kind = Kind::other;
    std::array<char, 128> name{};
    std::array<char, 96> driver{};
    std::uint32_t vendor_id = 0, device_id = 0, driver_id = 0, driver_version = 0, api_version = 0;
    bool storage8 = false, storage16 = false;
    Selection selection;
};
struct GlReceipt {
    bool available = false, software_hint = false, multiple_ids = false;
    std::array<char, 96> vendor{}, renderer{}, version{};
    std::array<char, 32> video_driver{};
    std::array<Uuid, 8> device_uuids{};
    std::size_t uuid_count = 0;
    std::optional<Uuid> driver_uuid;
    std::optional<Luid> luid;
};
enum class Match { same, different, unknown, multiple, conflict };
Match correlate(const VulkanReceipt&, const GlReceipt&) noexcept;
const char* match_name(Match) noexcept;

}  // namespace isle::gpu

#include "gpu_policy.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <mutex>
#include <stdexcept>

namespace isle::gpu {
namespace {

bool valid_uuid(const Uuid& uuid) noexcept {
    return std::any_of(uuid.begin(), uuid.end(), [](auto byte) { return byte != 0; });
}

bool valid_uuid(const std::optional<Uuid>& uuid) noexcept {
    return uuid && valid_uuid(*uuid);
}

template<class Char>
int hex_digit(Char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

template<class Char>
bool read_uuid(std::basic_string_view<Char> text, Uuid& uuid) noexcept {
    for (std::size_t i = 0; i < uuid.size(); ++i) {
        const int hi = hex_digit(text[2 * i]);
        const int lo = hex_digit(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        uuid[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return valid_uuid(uuid);
}

template<class Char>
std::optional<Pin> read_pin(std::basic_string_view<Char> text) noexcept {
    if (text.size() != 32 && (text.size() != 65 || text[32] != ':')) return {};
    Pin pin;
    if (!read_uuid(text, pin.device)) return {};
    if (text.size() == 65 && !read_uuid(text.substr(33), pin.driver.emplace())) return {};
    return pin;
}

// Vulkan API version encoding, with no dependency on the Vulkan headers.
constexpr std::uint32_t api_1_1 = (1u << 22) | (1u << 12);
constexpr std::uint32_t api_1_2 = (1u << 22) | (2u << 12);
struct Eligibility {
    bool api, queue, storage8, storage16;
    bool compatible() const noexcept { return api && queue && storage8 && storage16; }
};

Eligibility eligibility(const Candidate& c) noexcept {
    const auto api = std::min(c.instance_api, c.physical_api);
    if (((c.instance_api | c.physical_api) >> 29) != 0 || api < api_1_1) return {};
    const bool core = api >= api_1_2;
    return {true, c.graphics_compute,
            c.storage8_feature && (core || c.storage8_extension),
            c.storage16_feature && (core || c.storage16_extension)};
}

int rank(Kind kind) noexcept {
    switch (kind) {
    case Kind::discrete: return 0;
    case Kind::integrated: return 1;
    case Kind::cpu: return 2;
    case Kind::virtual_gpu:
    case Kind::other: return 3;
    }
    return 3;
}

bool matches(const Pin& pin, const Identity& id) noexcept {
    return valid_uuid(id.device_uuid) && id.device_uuid == pin.device &&
           (!pin.driver || (valid_uuid(id.driver_uuid) && id.driver_uuid == pin.driver));
}

// Find the smallest known key, preferring a usable UUID to a missing one.
// The driver UUID only orders drivers exposing the same device UUID.
bool key_less(const Identity& a, const Identity& b) noexcept {
    if (!valid_uuid(a.device_uuid)) return false;
    if (!valid_uuid(b.device_uuid)) return true;
    if (a.device_uuid != b.device_uuid) return a.device_uuid < b.device_uuid;
    return valid_uuid(a.driver_uuid) && (!valid_uuid(b.driver_uuid) || a.driver_uuid < b.driver_uuid);
}

bool could_tie(const Identity& id, const Identity& best) noexcept {
    return !valid_uuid(id.device_uuid) ||
           (id.device_uuid == best.device_uuid &&
            (!valid_uuid(id.driver_uuid) || id.driver_uuid == best.driver_uuid));
}

std::optional<Pci> mesa_pci(std::string_view text) noexcept {
    if (text.ends_with('!')) text.remove_suffix(1);
    if (!text.starts_with("pci-") || text.size() != 16 ||
        text[8] != '_' || text[11] != '_' || text[14] != '_') return {};
    const auto parse = [&](std::size_t offset, std::size_t count, std::uint32_t& field) {
        const auto* end = text.data() + offset + count;
        const auto result = std::from_chars(text.data() + offset, end, field, 16);
        return result.ec == std::errc{} && result.ptr == end;
    };
    Pci pci;
    if (!parse(4, 4, pci.domain) || !parse(9, 2, pci.bus) || !parse(12, 2, pci.device) ||
        !parse(15, 1, pci.function) || pci.device > 31 || pci.function > 7) return {};
    return pci;
}

struct Launch {
    std::mutex mutex;
    std::optional<Request> request;
};

Launch& launch() {
    static Launch state;
    return state;
}

bool valid_luid(const std::optional<Luid>& luid) noexcept {
    return luid && luid->node_mask &&
           std::any_of(luid->bytes.begin(), luid->bytes.end(), [](auto byte) { return byte != 0; });
}

}  // namespace

Selection select(const Request& request, std::span<const Candidate> visible) noexcept {
    Selection result;
    for (const auto& c : visible) {
        if (c.kind != Kind::discrete) continue;
        const auto supported = eligibility(c);
        ++result.visible_discrete;
        if (!supported.api) {
            // Old devices can be rejected before querying queues or storage features.
            ++result.rejected_discrete_api;
            continue;
        }
        result.rejected_discrete_queue += !supported.queue;
        result.rejected_discrete_storage8 += !supported.storage8;
        result.rejected_discrete_storage16 += !supported.storage16;
    }
    const auto fail = [&](SelectionError error) {
        result.error = error;
        return result;
    };
    result.ordinal_ignored = (request.require_cpu || request.pin) && (request.ordinal || request.ordinal_malformed);
    if (request.require_cpu && request.pin) return fail(SelectionError::conflict);
    if (request.pin) {
        result.reason = Reason::exact_pin;
        std::optional<std::size_t> match;
        for (std::size_t i = 0; i < visible.size(); ++i) {
            if (!matches(*request.pin, visible[i].identity)) continue;
            if (match) return fail(SelectionError::pin_ambiguous);
            match = i;
        }
        if (!match) return fail(SelectionError::pin_missing);
        if (!eligibility(visible[*match]).compatible()) return fail(SelectionError::incompatible);
        result.index = match;
        return result;
    }
    if (!request.require_cpu) {
        if (request.ordinal_malformed) return fail(SelectionError::invalid_ordinal);
        if (request.ordinal) {
            if (*request.ordinal >= 0 && static_cast<std::size_t>(*request.ordinal) < visible.size()) {
                result.reason = Reason::legacy_ordinal;
                const auto i = static_cast<std::size_t>(*request.ordinal);
                if (!eligibility(visible[i]).compatible()) return fail(SelectionError::incompatible);
                result.index = i;
                return result;
            }
            result.ordinal_ignored = true;
        }
        if (request.preferred_pci) {
            std::optional<std::size_t> match;
            for (std::size_t i = 0; i < visible.size(); ++i) {
                if (visible[i].identity.pci != request.preferred_pci) continue;
                if (match) {
                    match.reset(); // A PCI hint cannot distinguish drivers on the same adapter.
                    break;
                }
                match = i;
            }
            if (match && eligibility(visible[*match]).compatible()) {
                result.index = match;
                result.reason = request.performance_hint ? Reason::performance_hint : Reason::platform_preference;
                return result;
            }
            result.preference_unmet = true;
        }
        if (request.prefer_visible_order) {
            for (std::size_t i = 0; i < visible.size(); ++i) {
                if (!eligibility(visible[i]).compatible()) continue;
                result.index = i;
                result.reason = Reason::platform_preference;
                result.preference_unmet |= i != 0;
                return result;
            }
            result.preference_unmet = true;
        }
    } else {
        result.reason = Reason::cpu_required;
    }

    std::optional<std::size_t> best;
    int best_rank = 0;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const auto& c = visible[i];
        if (request.require_cpu && c.kind != Kind::cpu) continue;
        const auto candidate_rank = rank(c.kind);
        if (best && candidate_rank > best_rank) continue;
        if (!eligibility(c).compatible()) continue;
        if (!best || candidate_rank < best_rank || key_less(c.identity, visible[*best].identity)) {
            best = i;
            best_rank = candidate_rank;
        }
    }
    if (!best) return fail(request.require_cpu ? SelectionError::no_cpu : SelectionError::no_device);
    if (!request.require_cpu && visible[*best].kind == Kind::cpu) result.reason = Reason::software_fallback;

    // A missing key cannot prove it loses, but cannot put a known worse key back in contention.
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const auto& c = visible[i];
        if (rank(c.kind) != best_rank || !could_tie(c.identity, visible[*best].identity) ||
            !eligibility(c).compatible()) continue;
        if (result.index) {
            result.tie_unresolved = true;
            break;
        }
        result.index = i;
    }
    return result;
}

std::optional<Pin> parse_pin(std::string_view text) noexcept { return read_pin(text); }
std::optional<Pin> parse_pin(std::wstring_view text) noexcept { return read_pin(text); }

Request capture_launch(bool require_cpu, std::optional<Pin> pin) {
    Request request;
    request.require_cpu = require_cpu;
    request.pin = pin;
    if (const char* ordinal = std::getenv("GRANITE_VULKAN_DEVICE_INDEX")) {
        std::string_view text(ordinal);
        // from_chars accepts a leading minus, but not a leading plus.
        if (text.starts_with('+') && text.size() > 1 && text[1] >= '0' && text[1] <= '9') text.remove_prefix(1);
        std::int32_t value = 0;
        const auto* end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec == std::errc{} && parsed.ptr == end) request.ordinal = value;
        else request.ordinal_malformed = true;
    }
    if (const char* prime = std::getenv("DRI_PRIME"); prime && *prime) {
        request.platform_override = true;
        request.preferred_pci = mesa_pci(prime);
        request.prefer_visible_order = !request.preferred_pci;
    }
    constexpr const char* ordered_preferences[] = {
        "MESA_VK_DEVICE_SELECT", "MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE", "DRI_PRIME_FORCE_DEFAULT_DEVICE",
        "__NV_PRIME_RENDER_OFFLOAD", "__NV_PRIME_RENDER_OFFLOAD_PROVIDER", "__VK_LAYER_NV_optimus",
        "VK_LOADER_DEVICE_SELECT",
    };
    // Loader and dispatch configuration may constrain visibility or suppress Linux advice,
    // but on its own does not prefer the first of the adapters that remain visible.
    constexpr const char* dispatch_overrides[] = {
        "LIBGL_ALWAYS_SOFTWARE", "GALLIUM_DRIVER", "MESA_LOADER_DRIVER_OVERRIDE", "__GLX_VENDOR_LIBRARY_NAME",
        "VK_DRIVER_FILES", "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_LOADER_DRIVERS_SELECT",
        "VK_LOADER_DRIVERS_DISABLE", "VK_LOADER_DISABLE_SELECT",
        "VK_INSTANCE_LAYERS", "VK_LAYER_PATH", "VK_ADD_LAYER_PATH", "VK_IMPLICIT_LAYER_PATH",
        "VK_ADD_IMPLICIT_LAYER_PATH", "VK_LOADER_LAYERS_ENABLE", "VK_LOADER_LAYERS_DISABLE", "VK_LOADER_LAYERS_ALLOW",
    };
    const auto configured = [](const char* key) {
        const char* value = std::getenv(key);
        return value && *value;
    };
    request.prefer_visible_order = request.prefer_visible_order || std::ranges::any_of(ordered_preferences, configured);
    request.platform_override = request.platform_override || request.prefer_visible_order ||
                                std::ranges::any_of(dispatch_overrides, configured);
    return request;
}

void freeze_launch(Request request) {
    auto& state = launch();
    const std::lock_guard lock(state.mutex);
    if (state.request) throw std::logic_error("GPU launch request already frozen");
    state.request = request;
}

Request request_for(bool require_cpu) {
    auto& state = launch();
    const std::lock_guard lock(state.mutex);
    if (!state.request) state.request = capture_launch(false, {});
    auto request = *state.request;
    request.require_cpu |= require_cpu;
    return request;
}

Match correlate(const VulkanReceipt& vk, const GlReceipt& gl) noexcept {
    if (!gl.available) return Match::unknown;
    if (gl.multiple_ids || gl.uuid_count > 1) return Match::multiple;
    const bool compare_uuid = gl.uuid_count == 1 && valid_uuid(gl.device_uuids[0]) &&
                              valid_uuid(vk.identity.device_uuid);
    const bool compare_luid = valid_luid(vk.identity.luid) && valid_luid(gl.luid);
    const bool uuid_same = compare_uuid && vk.identity.device_uuid == gl.device_uuids[0];
    const bool luid_same = compare_luid && vk.identity.luid == gl.luid;
    if (compare_uuid && compare_luid && uuid_same != luid_same) return Match::conflict;
    if (uuid_same || luid_same) {
        if (valid_uuid(gl.driver_uuid) && valid_uuid(vk.identity.driver_uuid) &&
            gl.driver_uuid != vk.identity.driver_uuid) return Match::conflict;
        return Match::same;
    }
    if (compare_uuid || compare_luid) return Match::different;
    return Match::unknown;
}

const char* kind_name(Kind kind) noexcept {
    switch (kind) {
    case Kind::discrete: return "discrete";
    case Kind::integrated: return "integrated";
    case Kind::cpu: return "cpu";
    case Kind::virtual_gpu: return "virtual";
    case Kind::other: return "other";
    }
    return "unknown";
}

const char* reason_name(Reason reason) noexcept {
    switch (reason) {
    case Reason::automatic: return "automatic";
    case Reason::platform_preference: return "platform-preference";
    case Reason::performance_hint: return "performance-hint";
    case Reason::cpu_required: return "cpu-required";
    case Reason::exact_pin: return "exact-pin";
    case Reason::legacy_ordinal: return "legacy-ordinal";
    case Reason::software_fallback: return "software-fallback";
    }
    return "unknown";
}

const char* selection_error_name(SelectionError error) noexcept {
    switch (error) {
    case SelectionError::none: return "none";
    case SelectionError::conflict: return "conflicting CPU requirement and exact device pin";
    case SelectionError::invalid_ordinal: return "malformed GRANITE_VULKAN_DEVICE_INDEX";
    case SelectionError::pin_missing: return "exact device pin not visible";
    case SelectionError::pin_ambiguous: return "exact device pin matches multiple visible devices";
    case SelectionError::incompatible: return "requested device is incompatible with canonical Vulkan rendering";
    case SelectionError::no_cpu: return "no compatible visible CPU Vulkan device";
    case SelectionError::no_device: return "no compatible visible Vulkan device";
    }
    return "unknown Vulkan selection error";
}

const char* match_name(Match match) noexcept {
    switch (match) {
    case Match::same: return "same";
    case Match::different: return "different";
    case Match::unknown: return "unknown";
    case Match::multiple: return "multiple";
    case Match::conflict: return "conflict";
    }
    return "unknown";
}

}  // namespace isle::gpu

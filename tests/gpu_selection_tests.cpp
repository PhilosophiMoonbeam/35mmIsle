#include "../src/gpu_policy.hpp"

#include <algorithm>
#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace isle::gpu;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "GPU policy: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

Uuid uuid(std::uint8_t last_byte) {
    Uuid id{};
    id.back() = last_byte;
    return id;
}

constexpr std::uint32_t api_1_0 = 1u << 22;
constexpr std::uint32_t api_1_1 = api_1_0 | (1u << 12);
constexpr std::uint32_t api_1_2 = api_1_0 | (2u << 12);

Candidate compatible(Kind kind, std::uint8_t id) {
    Candidate c;
    c.kind = kind;
    c.identity.device_uuid = uuid(id);
    c.instance_api = c.physical_api = api_1_2;
    c.graphics_compute = c.storage8_feature = c.storage16_feature = true;
    return c;
}

void precedence() {
    auto adapters = std::array{compatible(Kind::integrated, 1), compatible(Kind::cpu, 2),
                               compatible(Kind::discrete, 3)};
    adapters[0].identity.pci = Pci{0, 2, 0, 0};
    adapters[2].identity.pci = Pci{0, 3, 0, 0};
    auto s = select({}, adapters);
    expect(s.index == 2 && s.reason == Reason::automatic, "automatic policy prefers a compatible discrete GPU");
    s = select({}, std::span(adapters).first(1));
    expect(s.index == 0 && s.visible_discrete == 0 && s.reason == Reason::automatic,
           "an invisible dGPU does not make a sole iGPU unsuitable");
    s = select({}, std::span(adapters).subspan(1, 1));
    expect(s.index == 0 && s.reason == Reason::software_fallback, "auto CPU downgrade discloses software fallback");

    Request r;
    r.platform_override = r.prefer_visible_order = true;
    s = select(r, adapters);
    expect(s.index == 0 && s.reason == Reason::platform_preference && !s.preference_unmet,
           "untyped platform intent takes compatible loader order over kind");
    adapters[0].graphics_compute = false;
    s = select(r, adapters);
    expect(s.index == 1 && s.reason == Reason::platform_preference && s.preference_unmet,
           "incompatible loader preference is disclosed, not used");
    adapters[0].graphics_compute = true;

    r.prefer_visible_order = false;
    r.preferred_pci = adapters[0].identity.pci;
    s = select(r, adapters);
    expect(s.index == 0 && s.reason == Reason::platform_preference, "explicit matching PCI beats device class");
    r.preferred_pci = Pci{0, 5, 0, 0};
    s = select(r, adapters);
    expect(s.index == 2 && s.preference_unmet && s.reason == Reason::automatic,
           "invisible PCI preference falls back only within the actual visible set");
    r = {};
    r.performance_hint = true;
    r.preferred_pci = adapters[2].identity.pci;
    s = select(r, adapters);
    expect(s.index == 2 && s.reason == Reason::performance_hint, "advisory performance PCI gets its own reason");
    adapters[2].graphics_compute = false;
    s = select(r, adapters);
    expect(s.index == 0 && s.preference_unmet && s.reason == Reason::automatic,
           "incompatible advisory PCI cannot bypass the compatibility filter");

    adapters[0].graphics_compute = false;
    adapters[2].graphics_compute = true;
    r.ordinal = 1;
    s = select(r, adapters);
    expect(s.index == 1 && s.reason == Reason::legacy_ordinal,
           "ordinal indexes the original visible list ahead of compatibility filtering and a usable PCI hint");
    r.ordinal = 0;
    expect(select(r, adapters).error == SelectionError::incompatible, "valid incompatible ordinal is strict");
    adapters[0].graphics_compute = true;
    adapters[2].graphics_compute = false;
    for (int invalid : {-1, 3}) {
        r.ordinal = invalid;
        s = select(r, adapters);
        expect(s.index == 0 && s.ordinal_ignored, "negative and out-of-range ordinals disclose automatic fallback");
    }
    r.ordinal.reset();
    r.ordinal_malformed = true;
    expect(select(r, adapters).error == SelectionError::invalid_ordinal, "malformed inherited ordinal fails");
    r.require_cpu = true;
    s = select(r, adapters);
    expect(s.index == 1 && s.reason == Reason::cpu_required && s.ordinal_ignored,
           "CPU requirement overrides and discloses a malformed inherited ordinal");
    expect(select(r, std::span(adapters).first(1)).error == SelectionError::no_cpu,
           "CPU requirement cannot silently substitute a graphics adapter");
    r.pin = Pin{uuid(1), {}};
    expect(select(r, adapters).error == SelectionError::conflict, "CPU requirement cannot override an exact pin");
}

void exact_pin() {
    const auto parsed = parse_pin("000000000000000000000000000000aB:000000000000000000000000000000Cd");
    expect(parsed && parsed->device == uuid(0xab) && parsed->driver == uuid(0xcd),
           "mixed-case hex parses both exact UUIDs");
    expect(parse_pin(L"000000000000000000000000000000aB:000000000000000000000000000000Cd") == parsed,
           "native wide flag word preserves exact UUIDs");
    expect(!parse_pin(L"000000000000000000000000000000\u01461"), "wide non-ASCII with an ASCII hex low byte is rejected");
    for (const char* bad : {"", "00000000000000000000000000000000", "00000000000000000000000000000001:",
                           "00000000000000000000000000000001:00000000000000000000000000000000",
                           "0000000000000000000000000000000x", "00000000000000000000000000000001 "})
        expect(!parse_pin(bad), "empty, zero, malformed or padded exact pin is rejected");

    auto adapters = std::array{compatible(Kind::discrete, 1), compatible(Kind::integrated, 1),
                               compatible(Kind::discrete, 3)};
    adapters[0].identity.driver_uuid = uuid(4);
    adapters[0].storage16_feature = false;
    adapters[1].identity.driver_uuid = uuid(5);
    Request r;
    r.prefer_visible_order = true;
    r.pin = parse_pin("00000000000000000000000000000001");
    expect(select(r, adapters).error == SelectionError::pin_ambiguous,
           "an incompatible duplicate still makes a device-only pin ambiguous");
    r.pin->driver = uuid(5);
    auto s = select(r, adapters);
    expect(s.index == 1 && s.reason == Reason::exact_pin && !s.ordinal_ignored,
           "driver qualification precedes inherited policy without claiming an absent ordinal was ignored");
    r.ordinal_malformed = true;
    s = select(r, adapters);
    expect(s.index == 1 && s.reason == Reason::exact_pin && s.ordinal_ignored,
           "exact pin overrides and discloses a malformed inherited ordinal");
    r.pin->driver = uuid(4);
    expect(select(r, adapters).error == SelectionError::incompatible, "incompatible exact pin never substitutes");
    r.pin->driver = uuid(6);
    expect(select(r, adapters).error == SelectionError::pin_missing, "missing driver-qualified pin never substitutes");
    r.pin = Pin{uuid(9), {}};
    expect(select(r, adapters).error == SelectionError::pin_missing, "a device outside the visible set cannot be pinned");
    adapters[0].identity.driver_uuid = uuid(5);
    r.pin = Pin{uuid(1), uuid(5)};
    expect(select(r, adapters).error == SelectionError::pin_ambiguous, "even a qualified pin must match uniquely");
}

void capabilities() {
    auto adapters = std::array{compatible(Kind::discrete, 1), compatible(Kind::integrated, 2)};
    auto& discrete = adapters.front();
    for (bool instance_limited : {false, true}) {
        discrete.instance_api = instance_limited ? api_1_0 : api_1_2;
        discrete.physical_api = instance_limited ? api_1_2 : api_1_0;
        discrete.storage8_extension = discrete.storage16_extension = true;
        const auto s = select({}, adapters);
        expect(s.index == 1 && s.visible_discrete == 1 && s.rejected_discrete_api == 1,
               "either API limit below Vulkan 1.1 rejects a visible dGPU");
        discrete.graphics_compute = discrete.storage8_feature = discrete.storage16_feature = false;
        const auto unqueried = select({}, adapters);
        expect(unqueried.rejected_discrete_api == 1 && unqueried.rejected_discrete_queue == 0 &&
               unqueried.rejected_discrete_storage8 == 0 && unqueried.rejected_discrete_storage16 == 0,
               "rejecting an old API does not claim failures of unqueried queue or storage support");
        discrete.graphics_compute = discrete.storage8_feature = discrete.storage16_feature = true;
        if (instance_limited) discrete.instance_api = api_1_1;
        else discrete.physical_api = api_1_1;
        expect(select({}, adapters).index == 0, "effective Vulkan 1.1 accepts both advertised extensions and features");
        discrete.storage8_feature = false;
        auto missing = select({}, adapters);
        expect(missing.index == 1 && missing.rejected_discrete_storage8 == 1,
               "the 1.1 storage8 extension name does not imply the feature");
        discrete.storage8_feature = true;
        discrete.storage16_feature = false;
        missing = select({}, adapters);
        expect(missing.index == 1 && missing.rejected_discrete_storage16 == 1,
               "the 1.1 storage16 extension name does not imply the feature");
        discrete.storage16_feature = true;
        discrete.storage8_extension = false;
        missing = select({}, adapters);
        expect(missing.index == 1 && missing.rejected_discrete_storage8 == 1,
               "effective Vulkan 1.1 cannot use unadvertised 8-bit storage");
        discrete.storage8_extension = true;
        discrete.storage16_extension = false;
        missing = select({}, adapters);
        expect(missing.index == 1 && missing.rejected_discrete_storage16 == 1,
               "effective Vulkan 1.1 cannot use unadvertised 16-bit storage");
    }
    discrete.instance_api = discrete.physical_api = api_1_2;
    discrete.storage8_extension = discrete.storage16_extension = false;
    expect(select({}, adapters).index == 0, "Vulkan 1.2 needs neither extension name nor optional fast-path features");
    discrete.storage8_feature = false;
    auto s = select({}, adapters);
    expect(s.index == 1 && s.rejected_discrete_storage8 == 1, "core promotion does not imply the 8-bit storage feature");
    discrete.storage8_feature = true;
    discrete.storage16_feature = false;
    s = select({}, adapters);
    expect(s.index == 1 && s.rejected_discrete_storage16 == 1, "core promotion does not imply the 16-bit storage feature");
    discrete.storage16_feature = true;
    discrete.graphics_compute = false;
    s = select({}, adapters);
    expect(s.index == 1 && s.rejected_discrete_queue == 1, "required graphics+compute queue cannot be skipped");
    adapters[1].graphics_compute = false;
    expect(select({}, adapters).error == SelectionError::no_device &&
           select({}, {}).error == SelectionError::no_device, "no eligible visible device fails whether empty or incompatible");
}

void expect_permutations(const std::array<Candidate, 3>& originals, const std::array<bool, 3>& contenders,
                         bool unresolved, const char* message) {
    std::array<std::size_t, 3> order{0, 1, 2};
    do {
        const auto adapters = std::array{originals[order[0]], originals[order[1]], originals[order[2]]};
        const auto first = std::find_if(order.begin(), order.end(), [&](auto i) { return contenders[i]; });
        const auto s = select({}, adapters);
        expect(s.index == static_cast<std::size_t>(first - order.begin()) && s.tie_unresolved == unresolved, message);
    } while (std::next_permutation(order.begin(), order.end()));
}

void tie_order() {
    const auto one = compatible(Kind::discrete, 1);
    const auto two = compatible(Kind::discrete, 2);
    const auto three = compatible(Kind::discrete, 3);
    expect_permutations({three, one, two}, {false, true, false}, false,
                        "same-class unique device UUIDs give permutation-stable selection");
    expect_permutations({two, one, two}, {false, true, false}, false,
                        "a duplicate losing device UUID cannot displace or create a tie with the unique winner");
    expect_permutations({three, one, one}, {false, true, true}, true,
                        "a duplicate winning device UUID falls back only within the winning group");
    expect_permutations({three, one, compatible(Kind::discrete, 0)}, {false, true, true}, true,
                        "an invalid device UUID cannot put a known worse adapter in the winning group");

    auto high_driver = one;
    auto low_driver = one;
    high_driver.identity.driver_uuid = uuid(8);
    low_driver.identity.driver_uuid = uuid(3);
    expect_permutations({high_driver, low_driver, two}, {false, true, false}, false,
                        "driver UUIDs disambiguate identical winning device UUIDs independently of loader order");
    expect_permutations({high_driver, low_driver, low_driver}, {false, true, true}, true,
                        "identical full keys break ties only between the winning drivers");
    expect_permutations({high_driver, low_driver, one}, {false, true, true}, true,
                        "a missing driver UUID cannot put a known worse driver in the winning group");
}

void correlation() {
    VulkanReceipt vk;
    vk.identity.device_uuid = uuid(1);
    vk.identity.driver_uuid = uuid(2);
    vk.identity.luid = Luid{{3}, 1};
    GlReceipt gl;
    gl.device_uuids[0] = uuid(1);
    gl.uuid_count = 1;
    expect(correlate(vk, gl) == Match::unknown, "unavailable GL does not produce identity evidence");
    gl.available = true;
    expect(correlate(vk, gl) == Match::same, "valid matching device UUID works without a driver UUID");
    gl.driver_uuid = uuid(8);
    expect(correlate(vk, gl) == Match::conflict, "driver UUID contradicts a matching device UUID");
    gl.driver_uuid = vk.identity.driver_uuid;
    gl.device_uuids[0] = uuid(4);
    expect(correlate(vk, gl) == Match::different, "matching driver UUID does not imply a matching device");
    gl.luid = vk.identity.luid;
    expect(correlate(vk, gl) == Match::conflict, "matching LUID cannot hide contradictory device UUIDs");
    gl.uuid_count = 0;
    expect(correlate(vk, gl) == Match::same, "valid matching LUID is sufficient without device UUIDs");
    gl.luid = Luid{{3}, 2};
    expect(correlate(vk, gl) == Match::different, "LUID evidence includes its node mask");
    gl.luid = Luid{{3}, 0};
    expect(correlate(vk, gl) == Match::unknown, "invalid LUID and matching driver UUID are not device evidence");
    gl.luid = Luid{{}, 1};
    gl.uuid_count = 1;
    gl.device_uuids[0] = uuid(0);
    expect(correlate(vk, gl) == Match::unknown, "all-zero device UUID and LUID bytes are not evidence of a mismatch");
    gl.uuid_count = 2;
    expect(correlate(vk, gl) == Match::multiple, "multiple device IDs cannot be reported as a same-device match");
    gl.uuid_count = 0;
    gl.multiple_ids = true;
    expect(correlate(vk, gl) == Match::multiple, "bounded GL receipt preserves explicit multiple-device evidence");
}

constexpr char ordinal_env[] = "GRANITE_VULKAN_DEVICE_INDEX";

void set_launch_env(const char* name, const char* value = nullptr) {
#ifdef _WIN32
    const int error = _putenv_s(name, value ? value : "");
#else
    const int error = value ? ::setenv(name, value, 1) : ::unsetenv(name);
#endif
    expect(error == 0, "could not set up the test process environment");
}

void expect_freeze_refused(const Request& replacement) {
    try {
        freeze_launch(replacement);
    } catch (const std::logic_error&) {
        return;
    }
    expect(false, "a published launch request cannot be frozen again");
}

// Last in this executable mode: explicit publication cannot be undone.
void explicit_launch() {
    for (const char* key : {
             ordinal_env, "DRI_PRIME", "MESA_VK_DEVICE_SELECT", "MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE",
             "DRI_PRIME_FORCE_DEFAULT_DEVICE", "LIBGL_ALWAYS_SOFTWARE", "GALLIUM_DRIVER",
             "MESA_LOADER_DRIVER_OVERRIDE", "__GLX_VENDOR_LIBRARY_NAME", "__NV_PRIME_RENDER_OFFLOAD",
             "__NV_PRIME_RENDER_OFFLOAD_PROVIDER", "__VK_LAYER_NV_optimus", "VK_DRIVER_FILES",
             "VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_LOADER_DRIVERS_SELECT", "VK_LOADER_DRIVERS_DISABLE",
             "VK_LOADER_DEVICE_SELECT", "VK_LOADER_DISABLE_SELECT", "VK_INSTANCE_LAYERS", "VK_LAYER_PATH",
             "VK_ADD_LAYER_PATH", "VK_IMPLICIT_LAYER_PATH", "VK_ADD_IMPLICIT_LAYER_PATH",
             "VK_LOADER_LAYERS_ENABLE", "VK_LOADER_LAYERS_DISABLE", "VK_LOADER_LAYERS_ALLOW",
         })
        set_launch_env(key);

    auto adapters = std::array{compatible(Kind::integrated, 1), compatible(Kind::discrete, 2),
                               compatible(Kind::cpu, 3)};
    adapters[0].identity.pci = Pci{0, 2, 0, 0};
    const auto dispatch_only = [&](const char* env, const char* value) {
        set_launch_env(env, value);
        const auto request = capture_launch(false, {});
        const auto s = select(request, adapters);
        expect(request.platform_override && s.index == 1 && s.reason == Reason::automatic,
               "inherited loader configuration suppresses advice without preferring the first visible adapter");
        set_launch_env(env);
    };
    dispatch_only("VK_INSTANCE_LAYERS", "VK_LAYER_KHRONOS_validation");
    dispatch_only("VK_DRIVER_FILES", "test-icd.json");

    set_launch_env(ordinal_env, "+1");
    set_launch_env("DRI_PRIME", "pci-0000_02_00_0");
    const Pin pin{uuid(1), {}};
    const auto captured = capture_launch(false, pin);
    set_launch_env(ordinal_env, "not-an-index");
    set_launch_env("DRI_PRIME", "1");
    const auto replacement = capture_launch(true, {});
    expect(replacement.ordinal_malformed && replacement.prefer_visible_order,
           "a separate capture uses the current inherited ordinal and ordered preference");
    freeze_launch(captured);
    set_launch_env(ordinal_env, "2");
    set_launch_env("DRI_PRIME");

    expect(select(request_for(true), adapters).error == SelectionError::conflict,
           "an owner-scoped CPU request conflicts with the frozen exact pin");
    expect_freeze_refused(replacement);
    const auto frozen = request_for(false);
    const auto s = select(frozen, adapters);
    expect(frozen.ordinal == 1 && !frozen.ordinal_malformed && !frozen.prefer_visible_order &&
           frozen.preferred_pci == adapters[0].identity.pci && s.index == 0 && s.reason == Reason::exact_pin &&
           s.ordinal_ignored,
           "publication retains the captured request across environment changes, CPU scope and rejected replacement");
}

// This mode starts in a fresh process with no explicit publication.
void lazy_launch() {
    const auto adapters = std::array{compatible(Kind::integrated, 1), compatible(Kind::discrete, 2),
                                     compatible(Kind::cpu, 3)};
    set_launch_env(ordinal_env, "0");
    constexpr std::size_t reader_count = 4;
    std::barrier phase(static_cast<std::ptrdiff_t>(reader_count + 1));
    std::array<std::jthread, reader_count> readers;
    for (auto& reader : readers) {
        reader = std::jthread([&] {
            phase.arrive_and_wait();
            const auto scoped = request_for(true);
            const auto cpu = select(scoped, adapters);
            expect(scoped.ordinal == 0 && cpu.index == 2 && cpu.reason == Reason::cpu_required && cpu.ordinal_ignored,
                   "concurrent first owners ignore the inherited ordinal only within their CPU scope");
            phase.arrive_and_wait();
            phase.arrive_and_wait();
            const auto normal = select(request_for(false), adapters);
            expect(normal.index == 0 && normal.reason == Reason::legacy_ordinal && !normal.ordinal_ignored,
                   "later readers still see the first ordinal and do not inherit another owner's CPU scope");
        });
    }
    phase.arrive_and_wait();
    phase.arrive_and_wait();
    // Change the environment only between completed and future reads.
    set_launch_env(ordinal_env, "1");
    phase.arrive_and_wait();
    for (auto& reader : readers) reader.join();
    expect_freeze_refused(capture_launch(false, {}));
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--lazy-launch") {
        lazy_launch();
        return 0;
    }
    expect(argc == 1, "unknown GPU selection test mode");
    precedence();
    exact_pin();
    capabilities();
    tie_order();
    correlation();
    explicit_launch();
}

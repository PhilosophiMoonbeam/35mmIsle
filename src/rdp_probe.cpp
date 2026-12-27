#include "rdp_fixture.hpp"
#include "gpu_vulkan.hpp"

#include "context.hpp"
#include "device.hpp"
#include "rdp_device.hpp"

#include <atomic>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace probe = isle::rdp_probe;
namespace gpu = isle::gpu;
constexpr std::string_view renderer_pin = "1cecd042b2619bc505c12bfdc713808386f2b54d";
#ifdef _WIN32
using Argument = wchar_t;
constexpr std::wstring_view cpu_argument = L"--cpu-device";
constexpr std::wstring_view device_argument = L"--vulkan-device";
constexpr std::wstring_view raw_argument = L"--raw-out";
constexpr std::wstring_view help_argument = L"--help";
constexpr std::wstring_view option_prefix = L"--";
#else
using Argument = char;
constexpr std::string_view cpu_argument = "--cpu-device";
constexpr std::string_view device_argument = "--vulkan-device";
constexpr std::string_view raw_argument = "--raw-out";
constexpr std::string_view help_argument = "--help";
constexpr std::string_view option_prefix = "--";
#endif

const char *stage_name(probe::StageKind kind)
{
    switch (kind) {
    case probe::StageKind::clear: return "clear";
    case probe::StageKind::geometry: return "geometry";
    case probe::StageKind::depth_copy: return "depth_copy";
    }
    throw std::runtime_error("invalid fixture stage kind");
}

class ErrorSink final : public RDP::ValidationInterface {
public:
    void record(const char *source, const char *message)
    {
        std::lock_guard lock(mutex_);
        ++errors_;
        std::cerr << "backend_error source=" << source << " message="
                  << std::quoted(message ? message : "(no diagnostic)") << '\n';
    }

    void report_rdp_crash(RDP::ValidationError, const char *message) override
    {
        record("rdp", message);
    }

    unsigned errors() const { return errors_.load(); }

private:
    std::atomic<unsigned> errors_{0};
    std::mutex mutex_;
};

void write_binary(const std::filesystem::path &path, std::span<const std::byte> bytes)
{
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
}

void write_raw_metadata(const std::filesystem::path &directory, const probe::Fixture &fixture)
{
    std::ofstream output(directory / "metadata.json");
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << "{\n  \"schema_version\":1,\n  \"scope\":\"original synthetic fixture only; no native frame, ROM, VI or game assets\",\n"
           << "  \"renderer_commit\":\"" << renderer_pin << "\",\n"
           << "  \"memory_layout\":\"little-endian host word-swapped N64: byte a at a^3, halfword a at u16[(a/2)^1], word a at u32[a/4]; hidden byte at a/2\",\n"
           << "  \"rdram_size\":" << probe::rdram_size << ",\n  \"hidden_size\":" << probe::hidden_size
           << ",\n  \"width\":" << probe::width << ",\n  \"height\":" << probe::height
           << ",\n  \"plane_bytes\":" << probe::plane_bytes
           << ",\n  \"color_base\":" << probe::color_base << ",\n  \"depth_base\":" << probe::depth_base
           << ",\n  \"before_base\":" << probe::before_base << ",\n  \"rdram_file_offset\":" << probe::color_base
           << ",\n  \"rdram_file_bytes\":" << probe::region_end - probe::color_base
           << ",\n  \"hidden_file_offset\":" << probe::color_base / 2
           << ",\n  \"hidden_file_bytes\":" << (probe::region_end - probe::color_base) / 2
           << ",\n  \"initial_rdram_byte\":165,\n  \"initial_hidden_byte\":0,\n"
           << "  \"words_encoding\":\"host-value RDP u32 integers in JSON, not RDRAM byte order\",\n"
           << "  \"words\":[";
    for (std::size_t index = 0; index < fixture.words.size(); ++index)
        output << (index ? "," : "") << fixture.words[index];
    output << "],\n  \"packets\":[";
    for (std::size_t index = 0; index < fixture.packets.size(); ++index) {
        const auto &packet = fixture.packets[index];
        output << (index ? "," : "") << "{\"word_offset\":" << packet.offset
               << ",\"word_count\":" << packet.word_count << '}';
    }
    output << "],\n  \"stages\":[";
    for (std::size_t index = 0; index < fixture.stages.size(); ++index) {
        const auto &stage = fixture.stages[index];
        output << (index ? "," : "") << "{\"name\":\"" << stage_name(stage.kind)
               << "\",\"first_packet\":" << stage.first_packet << ",\"packet_count\":" << stage.packet_count
               << ",\"rdram_file\":\"" << stage_name(stage.kind) << "-rdram.bin\",\"hidden_file\":\""
               << stage_name(stage.kind) << "-hidden.bin\"}";
    }
    output << "]\n}\n";
    output.close();
}

void report_device(const Vulkan::Context &context, const gpu::VulkanReceipt &receipt)
{
    const auto &features = context.get_enabled_device_features();
    const auto &selection = receipt.selection;
    std::cout << "vulkan_device name=" << std::quoted(receipt.name.data())
              << " vendor_id=" << receipt.vendor_id << " device_id=" << receipt.device_id
              << " type=" << context.get_gpu_props().deviceType << " driver_version=" << receipt.driver_version
              << " driver_id=" << receipt.driver_id << " api_version=" << receipt.api_version
              << " driver=" << std::quoted(receipt.driver.data()) << " kind=" << gpu::kind_name(receipt.kind)
              << " selection=" << gpu::reason_name(selection.reason)
              << " visible_discrete=" << selection.visible_discrete
              << " rejected_discrete_api=" << selection.rejected_discrete_api
              << " rejected_discrete_queue=" << selection.rejected_discrete_queue
              << " rejected_discrete_storage8=" << selection.rejected_discrete_storage8
              << " rejected_discrete_storage16=" << selection.rejected_discrete_storage16
              << " ordinal_ignored=" << selection.ordinal_ignored
              << " preference_unmet=" << selection.preference_unmet
              << " tie_unresolved=" << selection.tie_unresolved << '\n';
    std::cout << "vulkan_enabled_features storage_buffer_16bit=" << features.vk11_features.storageBuffer16BitAccess
              << " storage_buffer_8bit=" << features.vk12_features.storageBuffer8BitAccess
              << " shader_int16=" << features.enabled_features.shaderInt16
              << " shader_int8=" << features.vk12_features.shaderInt8
              << " timeline_semaphore=" << features.vk12_features.timelineSemaphore
              << " subgroup_size=" << features.vk11_props.subgroupSize
              << " subgroup_operations=" << features.vk11_props.subgroupSupportedOperations << '\n';
}

int run(int argc, Argument **argv)
{
    bool cpu_only = false;
    bool help = false;
    std::optional<gpu::Pin> pin;
    std::filesystem::path raw_directory;
    for (int index = 1; index < argc; ++index) {
        const std::basic_string_view<Argument> argument(argv[index]);
        if (argument == cpu_argument) {
            if (cpu_only) throw std::runtime_error("repeated --cpu-device");
            cpu_only = true;
        } else if (argument == device_argument) {
            if (pin) throw std::runtime_error("repeated --vulkan-device");
            if (index + 1 == argc || !(pin = gpu::parse_pin(std::basic_string_view<Argument>(argv[++index]))))
                throw std::runtime_error("--vulkan-device requires DEVICE_UUID[:DRIVER_UUID] (32 hex digits each)");
        } else if (argument == raw_argument && index + 1 < argc && raw_directory.empty()) {
            const std::basic_string_view<Argument> value(argv[++index]);
            if (value.empty() || value.starts_with(option_prefix))
                throw std::runtime_error("--raw-out requires a nonempty new directory");
            raw_directory = value;
        } else if (argument == help_argument) {
            help = true;
        } else {
            throw std::runtime_error("unknown or incomplete argument");
        }
    }
    if (cpu_only && pin) throw std::runtime_error("--cpu-device conflicts with --vulkan-device");
    if (help) {
        std::cout << "35mmisle-rdp-probe [--cpu-device | --vulkan-device DEVICE_UUID[:DRIVER_UUID]] [--raw-out NEW_DIRECTORY]\n"
                     "Runs only a bounded original three-stage 64x48 RDP fixture; no ROM/frame input.\n"
                     "Raw output: three stage snapshots of the 0x27000-byte region plus raw hidden bytes and packet metadata.\n";
        return 0;
    }
    if (!raw_directory.empty()) {
        // Inspect the entry without following symlinks, even with a trailing separator.
        // Only create_directory below acquires the destination.
        const auto status = !raw_directory.has_filename() && raw_directory.has_relative_path()
            ? std::filesystem::symlink_status(raw_directory.parent_path())
            : std::filesystem::symlink_status(raw_directory);
        if (std::filesystem::exists(status))
            throw std::runtime_error(std::filesystem::is_directory(status)
                ? "--raw-out directory already exists; refusing to overwrite"
                : "--raw-out destination already exists; refusing to overwrite");
    }
    if constexpr (std::endian::native != std::endian::little)
        throw std::runtime_error("the probe requires a little-endian host for its raw word-swapped memory contract");
    gpu::freeze_launch(gpu::capture_launch(cpu_only, pin));
    const auto fixture = probe::make_fixture();

    // Callbacks, dispatch binding and Device/Context owners survive the
    // processor's destructor, which idles its command ring.
    ErrorSink errors;
    const gpu::VulkanDispatchScope dispatch(nullptr, true);
    Vulkan::Context context;
    context.set_notification_callback([&errors](const char *message) { errors.record("vulkan", message); });
    const auto receipt = gpu::initialize_vulkan(context, gpu::request_for(false));
    report_device(context, receipt);
    Vulkan::Device device;
    device.set_context(context);
    const auto check_work_error = [&] {
        const auto error = device.get_work_error();
        if (error.result != VK_SUCCESS)
            throw std::runtime_error(std::string("actual Vulkan ") + error.operation +
                                     " failed (VkResult " + std::to_string(error.result) + ")");
    };
    const auto wait_device = [&] {
        const auto result = context.get_device_table().vkDeviceWaitIdle(context.get_device());
        check_work_error();
        if (result != VK_SUCCESS)
            throw std::runtime_error("actual Vulkan device completion failed");
    };
    RDP::CommandProcessor processor(device, nullptr, 0, probe::rdram_size, probe::hidden_size,
        RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_HIDDEN_RDRAM_BIT);
    processor.set_validation_interface(&errors);
    if (!processor.device_is_supported())
        throw std::runtime_error("actual Vulkan device does not satisfy pinned paraLLEl-RDP requirements");
    processor.idle();
    wait_device();
    if (errors.errors())
        throw std::runtime_error("real backend reported validation errors during cold initialization");
    if (!raw_directory.empty()) {
        if (!std::filesystem::create_directory(raw_directory))
            throw std::runtime_error("--raw-out directory already exists; refusing to overwrite");
        write_raw_metadata(raw_directory, fixture);
    }
    auto *rdram = static_cast<std::byte *>(processor.begin_read_rdram());
    check_work_error();
    auto *hidden = static_cast<std::byte *>(processor.begin_read_hidden_rdram());
    check_work_error();
    if (!rdram || !hidden)
        throw std::runtime_error("backend failed to map owned RDRAM/hidden memory");
    std::memset(rdram, 0xa5, probe::rdram_size);
    processor.end_write_rdram();
    check_work_error();
    std::memset(hidden, 0, probe::hidden_size);
    processor.end_write_hidden_rdram();
    check_work_error();
    std::cout << "fixture renderer_commit=" << renderer_pin << " width=" << probe::width
              << " height=" << probe::height << " stages=" << fixture.stages.size()
              << " packets=" << fixture.packets.size() << " words=" << fixture.words.size()
              << " scope=synthetic-only\n";

    std::size_t completed = 0;
    for (const auto &stage : fixture.stages) {
        const char *name = stage_name(stage.kind);
        try {
            if (stage.first_packet > fixture.packets.size() ||
                stage.packet_count > fixture.packets.size() - stage.first_packet)
                throw std::runtime_error("stage packet metadata exceeds fixture storage");
            unsigned triangles = 0, fills = 0, texture_rectangles = 0;
            std::size_t words = 0;
            for (std::size_t index = stage.first_packet; index < stage.first_packet + stage.packet_count; ++index) {
                const auto &packet = fixture.packets[index];
                if (packet.offset > fixture.words.size() || packet.word_count < 2 ||
                    packet.word_count > fixture.words.size() - packet.offset)
                    throw std::runtime_error("packet metadata exceeds fixture word storage");
                const auto opcode = (fixture.words[packet.offset] >> 24) & 0x3f;
                triangles += opcode >= 0x08 && opcode <= 0x0f;
                fills += opcode == 0x36;
                texture_rectangles += opcode == 0x24 || opcode == 0x25;
                words += packet.word_count;
                processor.enqueue_command(packet.word_count, fixture.words.data() + packet.offset);
            }
            // idle() flushes and waits on the real command/timeline work. There
            // is no VI end_frame or host-renderer substitute for completion.
            processor.idle();
            wait_device();
            const auto *rdram_bytes = static_cast<const std::byte *>(processor.begin_read_rdram());
            check_work_error();
            const auto *hidden_bytes = static_cast<const std::byte *>(processor.begin_read_hidden_rdram());
            check_work_error();
            if (!rdram_bytes || !hidden_bytes)
                throw std::runtime_error("completed backend memory mapping failed");
            const auto memory = std::span(rdram_bytes, probe::rdram_size);
            const auto hidden_memory = std::span(hidden_bytes, probe::hidden_size);
            if (errors.errors() != 0)
                throw std::runtime_error("real backend reported " + std::to_string(errors.errors()) + " validation errors");
            probe::validate_stage(stage.kind, memory, hidden_memory);
            if (!raw_directory.empty()) {
                write_binary(raw_directory / (std::string(name) + "-rdram.bin"),
                    memory.subspan(probe::color_base, probe::region_end - probe::color_base));
                write_binary(raw_directory / (std::string(name) + "-hidden.bin"),
                    hidden_memory.subspan(probe::color_base / 2, (probe::region_end - probe::color_base) / 2));
            }
            ++completed;
            std::cout << "stage name=" << name << " packets=" << stage.packet_count << " words=" << words
                      << " triangles=" << triangles << " fills=" << fills << " texture_rectangles=" << texture_rectangles
                      << " backend_errors=" << errors.errors() << " semantic_errors=0 timeline_complete=true\n";
        } catch (const std::exception &error) {
            std::cerr << "stage name=" << name << " complete=false error=" << std::quoted(error.what()) << '\n';
            throw;
        }
    }
    std::cout << "rdp_probe complete=true stages=" << completed
              << " errors=" << errors.errors() << " independent_reference_parity=not-established"
              << " vulkan_kind=" << gpu::kind_name(receipt.kind)
              << " vulkan_selection=" << gpu::reason_name(receipt.selection.reason) << '\n';
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::cerr << "rdp_probe complete=false error=" << std::quoted(error.what()) << '\n';
        return 1;
    }
}

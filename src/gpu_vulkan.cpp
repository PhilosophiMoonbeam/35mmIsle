#include "gpu_vulkan.hpp"

#include "context.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace isle::gpu {
namespace {
std::recursive_mutex& dispatch_mutex() {
    static std::recursive_mutex mutex;
    return mutex;
}

class VulkanQueryError : public std::runtime_error {
    using std::runtime_error::runtime_error;
};

bool loader_ready() { return Vulkan::Context::init_loader(nullptr); }

struct InstanceQueries {
    PFN_vkEnumeratePhysicalDevices devices;
    PFN_vkEnumerateDeviceExtensionProperties extensions;
    PFN_vkGetPhysicalDeviceProperties properties;
    PFN_vkGetPhysicalDeviceProperties2 properties2;
    PFN_vkGetPhysicalDeviceFeatures2 features2;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties queues;

    explicit InstanceQueries(VkInstance instance) {
        const auto proc = Vulkan::Context::get_instance_proc_addr();
        devices = reinterpret_cast<decltype(devices)>(proc(instance, "vkEnumeratePhysicalDevices"));
        extensions = reinterpret_cast<decltype(extensions)>(proc(instance, "vkEnumerateDeviceExtensionProperties"));
        properties = reinterpret_cast<decltype(properties)>(proc(instance, "vkGetPhysicalDeviceProperties"));
        properties2 = reinterpret_cast<decltype(properties2)>(proc(instance, "vkGetPhysicalDeviceProperties2"));
        features2 = reinterpret_cast<decltype(features2)>(proc(instance, "vkGetPhysicalDeviceFeatures2"));
        queues = reinterpret_cast<decltype(queues)>(proc(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
        if (!devices || !extensions || !properties || !properties2 || !features2 || !queues)
            throw VulkanQueryError("Vulkan instance is missing required query entry points");
    }
};

constexpr std::uint32_t max_enumeration_count = 65536;
template<class T, class Enumerate>
std::vector<T> enumerate(Enumerate query, const char* error) {
    std::vector<T> result;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        std::uint32_t count = 0;
        const auto status = query(&count, nullptr);
        if (status == VK_INCOMPLETE) continue;
        if (status != VK_SUCCESS || count > max_enumeration_count) throw VulkanQueryError(error);
        if (count == 0) return {};
        result.resize(count);
        const auto filled = query(&count, result.data());
        if (filled == VK_INCOMPLETE) continue;
        if (filled != VK_SUCCESS || count > result.size()) throw VulkanQueryError(error);
        result.resize(count);
        return result;
    }
    throw VulkanQueryError(error);
}

Kind physical_kind(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return Kind::discrete;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return Kind::integrated;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return Kind::cpu;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return Kind::virtual_gpu;
    default: return Kind::other;
    }
}

template<class T>
void add_to_chain(void*& chain, T& value, VkStructureType type) {
    value.sType = type;
    value.pNext = chain;
    chain = &value;
}

template<std::size_t N>
std::optional<std::array<std::uint8_t, N>> identifier(const std::uint8_t (&bytes)[N]) {
    if (std::ranges::none_of(bytes, [](auto byte) { return byte != 0; })) return {};
    std::array<std::uint8_t, N> result;
    std::ranges::copy(bytes, result.begin());
    return result;
}

template<std::size_t N, std::size_t M>
void copy_label(std::array<char, N>& out, const char (&in)[M]) {
    for (std::size_t i = 0; i < std::min(N - 1, M) && in[i]; ++i) {
        const auto c = static_cast<unsigned char>(in[i]);
        out[i] = c >= 0x20 && c <= 0x7e ? static_cast<char>(c) : '?';
    }
}

struct PhysicalDevice {
    VkPhysicalDevice handle;
    std::uint32_t primary_queue = VK_QUEUE_FAMILY_IGNORED;
    VkDriverId driver_id{};
    std::array<char, 96> driver_name{};
};

void observe(const InstanceQueries& queries, std::uint32_t api, PhysicalDevice& physical, Candidate& candidate) {
    VkPhysicalDeviceProperties core_properties{};
    queries.properties(physical.handle, &core_properties);
    candidate.kind = physical_kind(core_properties.deviceType);
    candidate.instance_api = api;
    candidate.physical_api = core_properties.apiVersion;
    const auto effective_api = std::min(api, candidate.physical_api);
    const auto extensions = enumerate<VkExtensionProperties>([&](auto* count, VkExtensionProperties* data) {
        return queries.extensions(physical.handle, nullptr, count, data);
    }, "Vulkan device extension enumeration failed or did not stabilize");
    const auto advertised = [&extensions](const char* name) {
        return std::ranges::any_of(extensions, [name](const auto& extension) {
            return std::strcmp(extension.extensionName, name) == 0;
        });
    };
    candidate.storage8_extension = advertised(VK_KHR_8BIT_STORAGE_EXTENSION_NAME);
    candidate.storage16_extension = advertised(VK_KHR_16BIT_STORAGE_EXTENSION_NAME);

    // Query identity before testing eligibility: even an unusable visible
    // device can make a pin ambiguous. ID properties are core at 1.1 (the
    // instance version), independently of the device's effective storage path.
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    VkPhysicalDeviceIDProperties ids{};
    VkPhysicalDeviceDriverProperties driver{};
    VkPhysicalDevicePCIBusInfoPropertiesEXT pci{};
    VkPhysicalDeviceDrmPropertiesEXT drm{};
    add_to_chain(properties.pNext, ids, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES);
    if (effective_api >= VK_API_VERSION_1_2 || advertised(VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME))
        add_to_chain(properties.pNext, driver, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES);
    if (advertised(VK_EXT_PCI_BUS_INFO_EXTENSION_NAME))
        add_to_chain(properties.pNext, pci, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT);
    if (advertised(VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME))
        add_to_chain(properties.pNext, drm, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT);
    queries.properties2(physical.handle, &properties);
    physical.driver_id = driver.driverID;
    copy_label(physical.driver_name, driver.driverName);
    candidate.identity.device_uuid = identifier(ids.deviceUUID);
    candidate.identity.driver_uuid = identifier(ids.driverUUID);
    if (ids.deviceLUIDValid == VK_TRUE && std::has_single_bit(ids.deviceNodeMask)) {
        auto& luid = candidate.identity.luid.emplace();
        std::ranges::copy(ids.deviceLUID, luid.bytes.begin());
        luid.node_mask = ids.deviceNodeMask;
    }
    if (pci.sType && pci.pciDomain <= 0xffff && pci.pciBus <= 0xff && pci.pciDevice <= 0x1f && pci.pciFunction <= 7)
        candidate.identity.pci = Pci{pci.pciDomain, pci.pciBus, pci.pciDevice, pci.pciFunction};
    if (drm.hasRender && drm.renderMajor > 0 && drm.renderMajor <= UINT32_MAX &&
        drm.renderMinor >= 0 && drm.renderMinor <= UINT32_MAX)
        candidate.identity.drm = Drm{static_cast<std::uint32_t>(drm.renderMajor), static_cast<std::uint32_t>(drm.renderMinor)};

    if (effective_api < VK_API_VERSION_1_1) return;
    std::uint32_t queue_count = 0;
    queries.queues(physical.handle, &queue_count, nullptr);
    if (queue_count > max_enumeration_count) throw VulkanQueryError("Vulkan queue enumeration exceeded its bound");
    if (queue_count != 0) {
        std::vector<VkQueueFamilyProperties> queues(queue_count);
        queries.queues(physical.handle, &queue_count, queues.data());
        if (queue_count > queues.size()) throw VulkanQueryError("Vulkan queue enumeration exceeded its capacity");
        constexpr auto flags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        for (std::uint32_t i = 0; i < queue_count; ++i) {
            if (queues[i].queueCount && (queues[i].queueFlags & flags) == flags) {
                candidate.graphics_compute = true;
                physical.primary_queue = i;
                break;
            }
        }
    }

    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    VkPhysicalDeviceVulkan11Features core11{};
    VkPhysicalDeviceVulkan12Features core12{};
    VkPhysicalDevice8BitStorageFeaturesKHR storage8{};
    VkPhysicalDevice16BitStorageFeaturesKHR storage16{};
    if (effective_api >= VK_API_VERSION_1_2) {
        add_to_chain(features.pNext, core11, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
        add_to_chain(features.pNext, core12, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    } else {
        if (candidate.storage8_extension)
            add_to_chain(features.pNext, storage8, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES);
        if (candidate.storage16_extension)
            add_to_chain(features.pNext, storage16, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES);
    }
    if (features.pNext) queries.features2(physical.handle, &features);
    candidate.storage8_feature = core12.storageBuffer8BitAccess || storage8.storageBuffer8BitAccess;
    candidate.storage16_feature = core11.storageBuffer16BitAccess || storage16.storageBuffer16BitAccess;
}

struct VisibleDevices {
    std::vector<PhysicalDevice> physical;
    std::vector<Candidate> candidates;
};

VisibleDevices scan(VkInstance instance, std::uint32_t api) {
    const InstanceQueries queries(instance);
    const auto handles = enumerate<VkPhysicalDevice>([&](auto* count, VkPhysicalDevice* data) {
        return queries.devices(instance, count, data);
    }, "Vulkan physical-device enumeration failed or did not stabilize");
    VisibleDevices visible;
    visible.physical.reserve(handles.size());
    visible.candidates.resize(handles.size());
    for (std::size_t i = 0; i < handles.size(); ++i) {
        if (!handles[i]) throw VulkanQueryError("Vulkan enumeration returned a null physical device");
        observe(queries, api, visible.physical.emplace_back(PhysicalDevice{handles[i]}), visible.candidates[i]);
    }
    return visible;
}

bool enabled_extension(const Vulkan::DeviceFeatures& features, const char* name) {
    for (std::uint32_t i = 0; i < features.num_device_extensions; ++i)
        if (std::strcmp(features.device_extensions[i], name) == 0) return true;
    return false;
}

#ifdef __linux__
bool mesa_hardware_driver(VkDriverId id) {
    switch (id) {
    case VK_DRIVER_ID_MESA_RADV:
    case VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA:
    case VK_DRIVER_ID_MESA_NVK:
        return true;
    default:
        return false;
    }
}

struct AdvisoryInstance {
    VkInstance handle = VK_NULL_HANDLE;
    PFN_vkDestroyInstance destroy = nullptr;
    ~AdvisoryInstance() { if (handle) destroy(handle, nullptr); }
};
#endif
} // namespace

VulkanDispatchScope::VulkanDispatchScope(const Vulkan::Context* context, bool retiring)
    : lock_(dispatch_mutex()), retiring_(retiring) {
    if (context) bind(*context);
}

VulkanDispatchScope::~VulkanDispatchScope() {
    if (retiring_ && volkGetLoadedInstance() != VK_NULL_HANDLE) volkLoadInstance(VK_NULL_HANDLE);
}

void VulkanDispatchScope::bind(const Vulkan::Context& context) {
    const auto instance = context.get_instance();
    if (instance != volkGetLoadedInstance()) volkLoadInstance(instance);
}

VulkanReceipt initialize_vulkan(Vulkan::Context& context, const Request& request) {
    const VulkanDispatchScope dispatch;
    if (!loader_ready()) throw VulkanQueryError("Vulkan loader initialization failed");
    if (!context.init_instance(nullptr, 0)) throw VulkanQueryError("headless Vulkan instance initialization failed");
    const auto instance_api = context.get_enabled_device_features().instance_api_core_version;
    const auto visible = scan(context.get_instance(), instance_api);
    const auto selection = select(request, visible.candidates);
    if (!selection.index) {
        throw std::runtime_error(std::string("Vulkan selection failed: ") + selection_error_name(selection.error) +
            " visible_discrete=" + std::to_string(selection.visible_discrete) +
            " rejected_discrete_api=" + std::to_string(selection.rejected_discrete_api) +
            " rejected_discrete_queue=" + std::to_string(selection.rejected_discrete_queue) +
            " rejected_discrete_storage8=" + std::to_string(selection.rejected_discrete_storage8) +
            " rejected_discrete_storage16=" + std::to_string(selection.rejected_discrete_storage16));
    }
    const auto& physical = visible.physical[*selection.index];
    const auto& candidate = visible.candidates[*selection.index];
    // Commit exactly once. A logical creation failure is not permission to
    // redirect work (even for automatic policy).
    if (!context.init_device(physical.handle, VK_NULL_HANDLE, nullptr, 0))
        throw std::runtime_error("selected Vulkan logical device initialization failed");
    if (context.get_gpu() != physical.handle || context.get_device() == VK_NULL_HANDLE)
        throw std::runtime_error("Vulkan initialization did not commit the selected device");

    const auto& queue = context.get_queue_info();
    const auto& features = context.get_enabled_device_features();
    constexpr auto graphics = Vulkan::QUEUE_INDEX_GRAPHICS;
    if (!queue.queues[graphics] || !queue.counts[graphics] || queue.family_indices[graphics] != physical.primary_queue ||
        !context.get_device_table().vkDeviceWaitIdle || features.device_api_core_version < VK_API_VERSION_1_1)
        throw std::runtime_error("selected Vulkan device did not enable the required API/graphics-compute queue");
    const bool core = features.device_api_core_version >= VK_API_VERSION_1_2;
    const bool storage8 = features.vk12_features.storageBuffer8BitAccess &&
        (core || (features.storage_8bit_features.storageBuffer8BitAccess &&
                  enabled_extension(features, VK_KHR_8BIT_STORAGE_EXTENSION_NAME)));
    const bool storage16 = features.vk11_features.storageBuffer16BitAccess &&
        (core || (features.storage_16bit_features.storageBuffer16BitAccess &&
                  enabled_extension(features, VK_KHR_16BIT_STORAGE_EXTENSION_NAME)));
    if (!storage8 || !storage16)
        throw std::runtime_error("selected Vulkan device did not enable required 8-bit and 16-bit buffer storage");

    const auto& properties = context.get_gpu_props();
    if (request.require_cpu && properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
        throw std::runtime_error("selected Vulkan device is not the required CPU device");
    VulkanReceipt receipt{};
    receipt.identity = candidate.identity;
    receipt.kind = physical_kind(properties.deviceType);
    copy_label(receipt.name, properties.deviceName);
    receipt.driver = physical.driver_name;
    receipt.vendor_id = properties.vendorID;
    receipt.device_id = properties.deviceID;
    receipt.driver_id = features.driver_id;
    receipt.driver_version = properties.driverVersion;
    receipt.api_version = properties.apiVersion;
    receipt.storage8 = storage8;
    receipt.storage16 = storage16;
    receipt.selection = selection;
    return receipt;
}

std::optional<Pci> mesa_performance_pci(const Request& request) {
#ifdef __linux__
    if (request.require_cpu || request.pin || request.ordinal || request.ordinal_malformed ||
        request.platform_override || request.prefer_visible_order || request.preferred_pci)
        return {};
    PFN_vkGetInstanceProcAddr proc;
    {
        const VulkanDispatchScope dispatch;
        if (!loader_ready()) return {};
        proc = Vulkan::Context::get_instance_proc_addr();
    }
    const auto instance_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(proc(nullptr, "vkEnumerateInstanceVersion"));
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(proc(nullptr, "vkCreateInstance"));
    std::uint32_t api = 0;
    if (!create || !instance_version || instance_version(&api) != VK_SUCCESS || api < VK_API_VERSION_1_1)
        return {};
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Granite";
    app.pEngineName = "Granite";
    app.apiVersion = std::min(api, VK_API_VERSION_1_3);
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    AdvisoryInstance instance;
    VkInstance handle = VK_NULL_HANDLE;
    if (create(&info, nullptr, &handle) != VK_SUCCESS) return {};
    instance.destroy = reinterpret_cast<PFN_vkDestroyInstance>(proc(handle, "vkDestroyInstance"));
    instance.handle = handle;
    try {
        const auto visible = scan(handle, app.apiVersion);
        const auto selection = select(request, visible.candidates);
        if (!selection.index || selection.tie_unresolved) return {};
        const auto index = *selection.index;
        const auto& chosen = visible.candidates[index];
        if (chosen.kind != Kind::discrete || !chosen.identity.pci ||
            !mesa_hardware_driver(visible.physical[index].driver_id)) return {};
        // One advertised PCI identity for the selected card, and evidence of
        // another PCI GPU. An additional CPU ICD isn't a hybrid setup.
        bool alternate = false;
        for (std::size_t i = 0; i < visible.candidates.size(); ++i) {
            const auto& other = visible.candidates[i];
            if (i == index || !other.identity.pci) continue;
            if (other.identity.pci == chosen.identity.pci) return {};
            alternate |= other.kind == Kind::discrete || other.kind == Kind::integrated;
        }
        if (alternate) return chosen.identity.pci;
    } catch (const VulkanQueryError&) {
        return {}; // Instance-only observation is advisory; actual init fails truthfully.
    }
#else
    (void)request;
#endif
    return {};
}
} // namespace isle::gpu

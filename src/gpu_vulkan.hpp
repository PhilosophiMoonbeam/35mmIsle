#ifndef ISLE_GPU_VULKAN_HPP
#define ISLE_GPU_VULKAN_HPP

#include "gpu_policy.hpp"

#include <mutex>

namespace Vulkan { class Context; }

namespace isle::gpu {
VulkanReceipt initialize_vulkan(Vulkan::Context&, const Request&);
std::optional<Pci> mesa_performance_pci(const Request&);

// Pinned Granite uses Volk globals for instance commands, including physical
// device queries in the allocator. Keep a context bound through any command
// ring work it starts, until the ring reaches its completion fence.
class VulkanDispatchScope {
public:
    explicit VulkanDispatchScope(const Vulkan::Context* context = nullptr, bool retiring = false);
    ~VulkanDispatchScope();
    void bind(const Vulkan::Context& context);

private:
    std::unique_lock<std::recursive_mutex> lock_;
    bool retiring_;
};
} // namespace isle::gpu
#endif

#include "gpu_linux.hpp"

#ifdef __linux__
#include "gpu_policy.hpp"
#include "gpu_vulkan.hpp"

#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <unistd.h>

namespace isle::gpu {
namespace {

bool has_local_x11_display() noexcept
{
    const char* display = std::getenv("DISPLAY");
    if (!display) return false;
    std::string_view name(display);
    if (name.starts_with("unix/")) name.remove_prefix(5);
    else if (name.starts_with("local/")) name.remove_prefix(6);
    else if (name.starts_with("unix:")) name.remove_prefix(4);
    // A local display name is only a prerequisite, not evidence that the GL context will work.
    return name.starts_with(':') && name.size() > 1 && name[1] >= '0' && name[1] <= '9';
}

bool has_graphics_override() noexcept
{
    // An inherited choice, even if empty, is not ours to replace. Do not probe a
    // different route when dispatch, software rendering, or the session was selected explicitly.
    constexpr const char* overrides[] = {
        "DRI_PRIME", "MESA_VK_DEVICE_SELECT", "MESA_VK_DEVICE_SELECT_FORCE_DEFAULT_DEVICE", "NODEVICE_SELECT",
        "MESA_LOADER_DRIVER_OVERRIDE", "GALLIUM_DRIVER", "LIBGL_DRIVERS_PATH",
        "LIBGL_ALWAYS_SOFTWARE", "LIBGL_ALWAYS_INDIRECT", "EGL_PLATFORM", "GBM_BACKEND",
        "__NV_PRIME_RENDER_OFFLOAD", "__NV_PRIME_RENDER_OFFLOAD_PROVIDER", "__VK_LAYER_NV_optimus",
        "__GLX_VENDOR_LIBRARY_NAME", "__EGL_VENDOR_LIBRARY_FILENAMES", "__EGL_VENDOR_LIBRARY_DIRS",
        "AMD_VULKAN_ICD", "VK_ICD_FILENAMES", "VK_DRIVER_FILES", "VK_ADD_DRIVER_FILES",
        "VK_LOADER_DEVICE_SELECT", "VK_LOADER_DISABLE_SELECT", "VK_LOADER_DRIVERS_SELECT", "VK_LOADER_DRIVERS_DISABLE",
        "VK_INSTANCE_LAYERS", "VK_LAYER_PATH", "VK_ADD_LAYER_PATH",
        "VK_IMPLICIT_LAYER_PATH", "VK_ADD_IMPLICIT_LAYER_PATH",
        "VK_LOADER_LAYERS_ENABLE", "VK_LOADER_LAYERS_DISABLE", "VK_LOADER_LAYERS_ALLOW",
        "SDL_VIDEO_DRIVER", "SDL_VIDEODRIVER", "SDL_VIDEO_FORCE_EGL", "SDL_OPENGL_LIBRARY", "SDL_EGL_LIBRARY",
        "WAYLAND_SOCKET",
    };
    for (const char* name : overrides) {
        if (std::getenv(name)) return true;
    }

    // GLVND checks __GLX_FORCE_VENDOR_LIBRARY_%d before the global vendor.
    // Honor overrides for any screen without querying the X server.
    constexpr std::string_view screen_prefix = "__GLX_FORCE_VENDOR_LIBRARY_";
    for (auto entry = ::environ; entry && *entry; ++entry) {
        std::string_view name(*entry);
        if (!name.starts_with(screen_prefix)) continue;
        name.remove_prefix(screen_prefix.size());
        const auto separator = name.find_first_not_of("0123456789");
        if (separator != 0 && separator != name.npos && name[separator] == '=') return true;
    }
    return false;
}

} // namespace

void prepare_linux_preference(Request& request)
{
    if (request.require_cpu || request.pin || request.ordinal || request.ordinal_malformed ||
        request.platform_override || request.prefer_visible_order || request.performance_hint || request.preferred_pci ||
        !has_local_x11_display() || has_graphics_override()) return;

    const auto pci = mesa_performance_pci(request);
    if (!pci || pci->domain > 0xffff || pci->bus > 0xff || pci->device > 0x1f || pci->function > 7) return;

    char preference[sizeof("pci-0000_00_00_0")];
    std::snprintf(preference, sizeof(preference), "pci-%04x_%02x_%02x_%x",
                  static_cast<unsigned>(pci->domain), static_cast<unsigned>(pci->bus),
                  static_cast<unsigned>(pci->device), static_cast<unsigned>(pci->function));
    // No '!': keep the complete Vulkan device list. A pre-existing variable
    // makes non-overwriting setenv report success without changing anything.
    if (std::getenv("DRI_PRIME") || ::setenv("DRI_PRIME", preference, 0) != 0) return;

    request.preferred_pci = pci;
    request.performance_hint = true;
}

} // namespace isle::gpu
#endif

#include "gpu_gl.hpp"

#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <bit>
#include <string_view>

namespace isle::gpu {
namespace {

template<class Proc>
Proc gl_proc(const char* name) noexcept {
    const auto proc = SDL_GL_GetProcAddress(name);
#ifdef _WIN32
    // Some WGL implementations return non-null failure sentinels.
    const auto address = reinterpret_cast<std::uintptr_t>(proc);
    if (address <= 3 || address == static_cast<std::uintptr_t>(-1)) return nullptr;
#endif
    return reinterpret_cast<Proc>(proc);
}

template<std::size_t N, class Char>
void copy_text(std::array<char, N>& out, const Char* text) noexcept {
    if (!text) return;
    for (std::size_t i = 0; i + 1 < N && text[i]; ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        out[i] = c >= 0x20 && c <= 0x7e ? static_cast<char>(c) : '?';
    }
}

template<std::size_t N>
bool nonzero(const std::array<std::uint8_t, N>& id) noexcept {
    return std::ranges::any_of(id, [](auto byte) { return byte != 0; });
}

bool software_renderer(std::string_view renderer) noexcept {
    constexpr std::string_view markers[] = {
        "llvmpipe", "softpipe", "swrast", "software rasterizer", "swiftshader", "gdi generic",
    };
    const auto matches = [](char c, char lower) {
        return c == lower || (c >= 'A' && c <= 'Z' && c - 'A' + 'a' == lower);
    };
    return std::ranges::any_of(markers, [&](auto marker) {
        return !std::ranges::search(renderer, marker, matches).empty();
    });
}

void observe_uuids(GlReceipt& receipt, decltype(&glGetIntegerv) get_integer,
                   PFNGLGETUNSIGNEDBYTEVEXTPROC get_bytes,
                   PFNGLGETUNSIGNEDBYTEI_VEXTPROC get_indexed_bytes) noexcept {
    static_assert(Uuid{}.size() == GL_UUID_SIZE_EXT);
    GLint count = 0;
    get_integer(GL_NUM_DEVICE_UUIDS_EXT, &count);
    if (count <= 0) return;
    receipt.multiple_ids = count > 1;
    if (static_cast<std::size_t>(count) > receipt.device_uuids.size()) return;

    for (GLint i = 0; i < count; ++i) {
        auto& id = receipt.device_uuids[static_cast<std::size_t>(i)];
        get_indexed_bytes(GL_DEVICE_UUID_EXT, static_cast<GLuint>(i), id.data());
        if (!nonzero(id)) {
            // Never expose a partial device list or fall back to unindexed UUIDs.
            receipt.device_uuids = {};
            return;
        }
    }
    receipt.uuid_count = static_cast<std::size_t>(count);

    Uuid driver{};
    get_bytes(GL_DRIVER_UUID_EXT, driver.data());
    if (nonzero(driver)) receipt.driver_uuid = driver;
}

} // namespace

GlReceipt observe_current_gl() noexcept {
    GlReceipt receipt{};
    if (!SDL_GL_GetCurrentContext() || !SDL_GL_GetCurrentWindow()) return receipt;

    const auto get_string = gl_proc<decltype(&glGetString)>("glGetString");
    if (!get_string) return receipt;
    copy_text(receipt.vendor, get_string(GL_VENDOR));
    copy_text(receipt.renderer, get_string(GL_RENDERER));
    copy_text(receipt.version, get_string(GL_VERSION));
    copy_text(receipt.video_driver, SDL_GetCurrentVideoDriver());
    receipt.available = receipt.vendor.front() && receipt.renderer.front() && receipt.version.front();
    if (!receipt.available) return receipt;
    // Text can indicate known software rendering, never establish a physical match.
    receipt.software_hint = software_renderer(receipt.renderer.data());

    const bool memory = SDL_GL_ExtensionSupported("GL_EXT_memory_object");
    const bool semaphore = SDL_GL_ExtensionSupported("GL_EXT_semaphore");
    if (!memory && !semaphore) return receipt;

    const auto get_integer = gl_proc<decltype(&glGetIntegerv)>("glGetIntegerv");
    const auto get_bytes = gl_proc<PFNGLGETUNSIGNEDBYTEVEXTPROC>("glGetUnsignedBytevEXT");
    if (!get_integer || !get_bytes) return receipt;
    if (const auto get_indexed_bytes = gl_proc<PFNGLGETUNSIGNEDBYTEI_VEXTPROC>("glGetUnsignedBytei_vEXT")) {
        observe_uuids(receipt, get_integer, get_bytes, get_indexed_bytes);
    }

#ifdef _WIN32
    if ((memory && SDL_GL_ExtensionSupported("GL_EXT_memory_object_win32")) ||
        (semaphore && SDL_GL_ExtensionSupported("GL_EXT_semaphore_win32"))) {
        Luid luid{};
        static_assert(luid.bytes.size() == GL_LUID_SIZE_EXT);
        GLint mask = 0;
        get_integer(GL_DEVICE_NODE_MASK_EXT, &mask);
        luid.node_mask = static_cast<std::uint32_t>(mask);
        if (std::has_single_bit(luid.node_mask)) {
            get_bytes(GL_DEVICE_LUID_EXT, luid.bytes.data());
            if (nonzero(luid.bytes)) receipt.luid = luid;
        } else if (luid.node_mask != 0) {
            receipt.multiple_ids = true;
        }
    }
#endif
    return receipt;
}

} // namespace isle::gpu

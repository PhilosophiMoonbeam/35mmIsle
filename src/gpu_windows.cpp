#include <windows.h>

// Driver hints read from the product EXE, not an application setting or a
// Vulkan selection. In particular, AMD PowerXpress does not cover Vulkan.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}

#pragma once

#include "gpu_policy.hpp"

namespace isle::gpu {

// Call at a quiescent point on the thread owning the actual SDL GL context.
// Adapter identifiers in this snapshot are private correlation evidence.
GlReceipt observe_current_gl() noexcept;

} // namespace isle::gpu

#pragma once

#ifdef __linux__
namespace isle::gpu {

struct Request;

// Product launch only, before freezing the request or starting SDL or workers.
void prepare_linux_preference(Request& request);

} // namespace isle::gpu
#endif

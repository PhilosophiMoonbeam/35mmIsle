#ifndef ISLE_SOUND_REQUEST_HPP
#define ISLE_SOUND_REQUEST_HPP

#include "game_audio.hpp"
#include "sound_request.h"

namespace isle::game_audio {
static_assert(sound_slots < UINT8_MAX);

inline IsleSoundRequest capture_request(const Session& audio, int slot) noexcept {
    return {static_cast<std::uint8_t>(slot), audio.sound_request_serial(static_cast<unsigned>(slot))};
}

inline bool owns_request(const Session& audio, IsleSoundRequest request) noexcept {
    return request.serial != 0 && audio.sound_request_serial(request.slot) == request.serial;
}
} // namespace isle::game_audio

#endif

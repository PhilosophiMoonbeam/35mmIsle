#ifndef ISLE_SOUND_REQUEST_H
#define ISLE_SOUND_REQUEST_H

#include <stdint.h>

/* The authored byte handle plus native custody of that exact GAME request. */
typedef struct IsleSoundRequest {
    uint8_t slot;
    uint64_t serial;
} IsleSoundRequest;

#endif

#ifndef T1_AUDIO_H
#define T1_AUDIO_H

#include "T1_stdint.h"
#include "T1_macro_settings.h"

#if T1_AUDIO_ACTIVE == T1_ACTIVE

#define T1_AUDIO_CHUNK_FRAMES 750
#define T1_AUDIO_PLATFORM_CHUNKS 2
#define T1_AUDIO_PLATFORM_FRAMES \
    (T1_AUDIO_CHUNK_FRAMES * T1_AUDIO_PLATFORM_CHUNKS)

typedef void (* T1AudioFill)(int16_t * out, uint32_t frames, void * user);

void T1_audio_start(T1AudioFill fill, void * user, u8 * good);

// runs on the platform's audio thread
void T1_audio_fill_platform(s16 * out, u32 frames);

#elif T1_AUDIO_ACTIVE == T1_INACTIVE
#else
#error "T1_AUDIO_ACTIVE undefined"
#endif // T1_AUDIO_ACTIVE

#endif // T1_AUDIO_H

#ifndef AUDIO_RELAY_H
#define AUDIO_RELAY_H

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef _WIN32
#define MA_ENABLE_WASAPI
#else
#define MA_ENABLE_COREAUDIO
#endif
#include "vendor/miniaudio.h"

enum { rate = 48000, channels = 2, frame_bytes = 4, block = 480 };
// Keep the v1 wire signature compatible with existing Windows helpers.
#define STREAM_MAGIC "NUC-PCM/1\n"

typedef struct {
    ma_device device;
    ma_pcm_rb queue;
} audio;

int audio_start(audio *a, ma_device_type type, ma_device_data_proc callback, void *user);
void audio_close(audio *a);
ma_uint32 audio_push(audio *a, const void *src, ma_uint32 frames);
ma_uint32 audio_pull(audio *a, void *dst, ma_uint32 frames);
#endif

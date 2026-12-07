#define MINIAUDIO_IMPLEMENTATION
#include "audio.h"
#include <stdio.h>
#include <string.h>

int audio_start(audio *a, ma_device_type type, ma_device_data_proc callback, void *user)
{
    ma_result result = ma_pcm_rb_init(ma_format_s16, channels, block * 8, NULL, NULL, &a->queue);
    if (result != MA_SUCCESS) goto failed;
    ma_device_config cfg = ma_device_config_init(type);
    cfg.capture.channels = cfg.playback.channels = channels;
    cfg.capture.format = cfg.playback.format = ma_format_s16;
    cfg.sampleRate = rate;
    cfg.periodSizeInFrames = block;
    cfg.dataCallback = callback;
    cfg.pUserData = user;
    result = ma_device_init(NULL, &cfg, &a->device);
    if (result != MA_SUCCESS) goto release_queue;
    result = ma_device_start(&a->device);
    if (result != MA_SUCCESS) {
        ma_device_uninit(&a->device);
        goto release_queue;
    }
    fprintf(stderr, "%s: %s\n", type == ma_device_type_loopback ? "Capture" : "Playback",
            type == ma_device_type_loopback ? a->device.capture.name : a->device.playback.name);
    return 0;
release_queue:
    ma_pcm_rb_uninit(&a->queue);
failed:
    fprintf(stderr, "Audio initialization failed: %s\n", ma_result_description(result));
    return 1;
}

void audio_close(audio *a)
{
    ma_device_uninit(&a->device);
    ma_pcm_rb_uninit(&a->queue);
}

ma_uint32 audio_push(audio *a, const void *src, ma_uint32 frames)
{
    ma_uint32 done = 0;
    while (done < frames) {
        void *out;
        ma_uint32 n = frames - done;
        if (ma_pcm_rb_acquire_write(&a->queue, &n, &out) != MA_SUCCESS || !n) break;
        memcpy(out, (const char *)src + done * frame_bytes, n * frame_bytes);
        ma_pcm_rb_commit_write(&a->queue, n);
        done += n;
    }
    return done;
}

ma_uint32 audio_pull(audio *a, void *dst, ma_uint32 frames)
{
    ma_uint32 done = 0;
    while (done < frames) {
        void *in;
        ma_uint32 n = frames - done;
        if (ma_pcm_rb_acquire_read(&a->queue, &n, &in) != MA_SUCCESS || !n) break;
        memcpy((char *)dst + done * frame_bytes, in, n * frame_bytes);
        ma_pcm_rb_commit_read(&a->queue, n);
        done += n;
    }
    return done;
}

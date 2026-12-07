#include "audio.h"
#include <windows.h>
#include <stdio.h>
#include <fcntl.h>
#include <io.h>

typedef struct {
    audio a;
    HANDLE ready;
} capture;

static void on_capture(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    capture *c = d->pUserData;
    (void)out;
    if (in && audio_push(&c->a, in, frames)) SetEvent(c->ready);
}

int main(void)
{
    capture c = {0};
    c.ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!c.ready) return 1;
    if (audio_start(&c.a, ma_device_type_loopback, on_capture, &c)) {
        CloseHandle(c.ready);
        return 1;
    }
    _setmode(_fileno(stdout), _O_BINARY);
    setvbuf(stdout, NULL, _IONBF, 0);
    int ok = fputs(STREAM_MAGIC, stdout) >= 0;
    while (ok) {
        short pcm[block * channels];
        ma_uint32 frames = audio_pull(&c.a, pcm, block);
        if (!frames) {
            if (WaitForSingleObject(c.ready, 250) == WAIT_OBJECT_0) continue;
            if (!ma_device_is_started(&c.a.device)) break;
            // Probe the pipe even when WASAPI produces no samples.
            memset(pcm, 0, sizeof(pcm));
            frames = block;
        }
        ok = fwrite(pcm, frame_bytes, frames, stdout) == frames;
    }
    audio_close(&c.a);
    CloseHandle(c.ready);
    return ok ? 1 : 0;
}

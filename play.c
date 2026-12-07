#include "audio.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }

enum { target_frames = block * 2, catchup_frames = block * 6, max_rate_offset = rate / 200 };

typedef struct {
    audio a;
    ma_linear_resampler resampler;
    atomic_bool overflowed;
    float depth;
    ma_uint32 input_rate;
    int primed;
    uint64_t played;
    int peak;
} player;

static ma_uint32 render_pcm(player *p, int16_t *out, ma_uint32 frames)
{
    ma_pcm_rb *queue = &p->a.queue;
    int overflowed = atomic_exchange_explicit(&p->overflowed, 0, memory_order_relaxed);
    ma_uint32 depth = ma_pcm_rb_available_read(queue);
    if (overflowed || depth > catchup_frames) {
        // A full queue held the oldest part of a burst. Re-prime on fresh input.
        ma_uint32 keep = overflowed ? 0 : target_frames;
        ma_pcm_rb_seek_read(queue, depth - keep);
        depth = keep;
        p->primed = 0;
    }
    if (!p->primed) {
        if (depth < target_frames) return 0;
        ma_linear_resampler_reset(&p->resampler);
        p->depth = target_frames;
        p->primed = 1;
    }

    // Smooth packet jitter over a second and drain the resulting depth error over four seconds.
    p->depth += ((float)depth - p->depth) * frames / ((float)rate + frames);
    float offset = (p->depth - target_frames) / 4;
    ma_uint32 input_rate = rate + (int)lroundf(fmaxf(-max_rate_offset, fminf(max_rate_offset, offset)));
    if (input_rate != p->input_rate) {
        ma_linear_resampler_set_rate(&p->resampler, input_rate, rate);
        p->input_rate = input_rate;
    }

    ma_uint32 done = 0;
    while (done < frames) {
        void *in;
        ma_uint32 count = depth;
        if (ma_pcm_rb_acquire_read(queue, &count, &in) != MA_SUCCESS || !count) break;
        ma_uint64 consumed = count;
        ma_uint64 produced = frames - done;
        if (ma_linear_resampler_process_pcm_frames(&p->resampler, in, &consumed,
                                                   out + done * channels, &produced) != MA_SUCCESS) break;
        ma_pcm_rb_commit_read(queue, (ma_uint32)consumed);
        depth -= (ma_uint32)consumed;
        done += (ma_uint32)produced;
    }
    return done;
}

static void on_play(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    player *p = d->pUserData;
    (void)in;
    ma_uint32 n = render_pcm(p, out, frames);
    if (n < frames) {
        memset((char *)out + n * frame_bytes, 0, (frames - n) * frame_bytes);
        p->primed = 0;
    }
    p->played += n;
    const int16_t *samples = out;
    for (ma_uint32 i = 0; i < n * channels; i++) {
        int v = abs(samples[i]);
        if (v > p->peak) p->peak = v;
    }
}

static pid_t connect_host(const char *host, int *input)
{
    int pipefd[2];
    if (pipe(pipefd)) return -1;
    pid_t child = fork();
    if (child == 0) {
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(1);
        close(pipefd[0]);
        close(pipefd[1]);
        execl("/usr/bin/ssh", "ssh", "-nT", "-oBatchMode=yes", "-oConnectTimeout=8",
              "-oServerAliveInterval=5", "-oServerAliveCountMax=2", "--", host,
              ".\\audio-relay\\capture.exe", (char *)NULL);
        perror("ssh");
        _exit(1);
    }
    close(pipefd[1]);
    if (child < 0) close(pipefd[0]);
    *input = pipefd[0];
    return child;
}

// Keep short reads aligned to complete stereo frames.
static int receive_pcm(int fd, player *p)
{
    unsigned char data[block * frame_bytes + frame_bytes];
    size_t carry = 0;
    while (!stopping) {
        struct pollfd pipefd = { .fd = fd, .events = POLLIN };
        int ready = poll(&pipefd, 1, 250);
        if (!ready && ma_device_is_started(&p->a.device)) continue;
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        ssize_t n = read(fd, data + carry, block * frame_bytes);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        size_t total = carry + (size_t)n;
        ma_uint32 frames = (ma_uint32)(total / frame_bytes);
        if (audio_push(&p->a, data, frames) < frames)
            atomic_store_explicit(&p->overflowed, 1, memory_order_relaxed);
        carry = total % frame_bytes;
        memmove(data, data + total - carry, carry);
    }
    if (!stopping) fprintf(stderr, "Audio stream ended. Run the same command to reconnect.\n");
    return stopping ? 0 : 1;
}

static int read_header(int fd)
{
    const char expected[] = STREAM_MAGIC;
    for (size_t i = 0; i < sizeof(expected) - 1 && !stopping; i++) {
        char byte;
        if (read(fd, &byte, 1) != 1 || byte != expected[i]) {
            if (!stopping) fprintf(stderr, "Remote host failed to start a compatible audio stream.\n");
            return -1;
        }
    }
    return stopping ? -1 : 0;
}

static int play_stream(int fd)
{
    player p = { .input_rate = rate };
    ma_linear_resampler_config cfg = ma_linear_resampler_config_init(ma_format_s16, channels, rate, rate);
    cfg.lpfOrder = 0;
    ma_result status = ma_linear_resampler_init(&cfg, NULL, &p.resampler);
    if (status != MA_SUCCESS) {
        fprintf(stderr, "Resampler initialization failed: %s\n", ma_result_description(status));
        return 1;
    }
    int result = 1;
    if (audio_start(&p.a, ma_device_type_playback, on_play, &p) == 0) {
        fprintf(stderr, "Connected. Press Ctrl-C to stop.\n");
        result = receive_pcm(fd, &p);
        audio_close(&p.a);
        fprintf(stderr, "Played %llu frames; peak %d/32768.\n",
                (unsigned long long)p.played, p.peak);
    }
    ma_linear_resampler_uninit(&p.resampler, NULL);
    return result;
}

int main(int argc, char **argv)
{
    int help = argc == 2 && strcmp(argv[1], "--help") == 0;
    if (argc != 2 || !argv[1][0] || argv[1][0] == '-') {
        fputs("Usage: audio-relay <ssh-host>\n"
              "Play a Windows host's system audio on this Mac. Press Ctrl-C to stop.\n",
              help ? stdout : stderr);
        return help ? 0 : 2;
    }
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    int fd;
    pid_t child = connect_host(argv[1], &fd);
    if (child < 0) { perror("start ssh"); return 1; }
    int result = read_header(fd) == 0 ? play_stream(fd) : 1;
    close(fd);
    kill(child, SIGTERM);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    return stopping ? 0 : result;
}

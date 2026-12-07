#include "audio.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }

typedef struct {
    audio a;
    int primed;
    uint64_t played;
    int peak;
} player;

static void on_play(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    player *p = d->pUserData;
    (void)in;
    if (!p->primed) p->primed = ma_pcm_rb_available_read(&p->a.queue) >= block * 2;
    ma_uint32 n = p->primed ? audio_pull(&p->a, out, frames) : 0;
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

static pid_t connect_nuc(int *input)
{
    int pipefd[2];
    if (pipe(pipefd)) return -1;
    pid_t child = fork();
    if (child == 0) {
        if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(1);
        close(pipefd[0]);
        close(pipefd[1]);
        execl("/usr/bin/ssh", "ssh", "-nT", "-oBatchMode=yes", "-oConnectTimeout=8",
              "-oServerAliveInterval=5", "-oServerAliveCountMax=2", "nuc",
              ".\\nuc-speaker-bin\\capture.exe", (char *)NULL);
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
        audio_push(&p->a, data, (ma_uint32)(total / frame_bytes));
        carry = total % frame_bytes;
        memmove(data, data + total - carry, carry);
    }
    if (!stopping) fprintf(stderr, "Audio stream ended. Run nuc-speaker to reconnect.\n");
    return stopping ? 0 : 1;
}

static int read_header(int fd)
{
    const char expected[] = STREAM_MAGIC;
    for (size_t i = 0; i < sizeof(expected) - 1 && !stopping; i++) {
        char byte;
        if (read(fd, &byte, 1) != 1 || byte != expected[i]) {
            if (!stopping) fprintf(stderr, "NUC failed to start a compatible audio stream.\n");
            return -1;
        }
    }
    return stopping ? -1 : 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        fprintf(stderr, "Usage: nuc-speaker\nPlay the Windows NUC's audio here until Ctrl-C.\n");
        return argc == 2 && strcmp(argv[1], "--help") == 0 ? 0 : 2;
    }
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    int fd;
    pid_t child = connect_nuc(&fd);
    if (child < 0) { perror("start ssh"); return 1; }
    player p = {0};
    int result = 1;
    if (read_header(fd) == 0 && audio_start(&p.a, ma_device_type_playback, on_play, &p) == 0) {
        fprintf(stderr, "Connected. Press Ctrl-C to stop.\n");
        result = receive_pcm(fd, &p);
        audio_close(&p.a);
        fprintf(stderr, "Played %llu frames; peak %d/32768.\n",
                (unsigned long long)p.played, p.peak);
    }
    close(fd);
    kill(child, SIGTERM);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    return stopping ? 0 : result;
}

#include "audio.h"
#include <errno.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <uuid/uuid.h>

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

static pid_t connect_host(const char *host, int *input, int *control)
{
    static const char command[] = "powershell.exe -NoLogo -NoProfile -NonInteractive -EncodedCommand "
#include "remote-command.h"
    ;
    int output[2], upload[2];
    if (pipe(output)) return -1;
    if (pipe(upload)) {
        close(output[0]);
        close(output[1]);
        return -1;
    }
    pid_t child = fork();
    if (child == 0) {
        if (setpgid(0, 0) || dup2(upload[0], STDIN_FILENO) < 0 ||
            dup2(output[1], STDOUT_FILENO) < 0) _exit(1);
        close(upload[0]);
        close(upload[1]);
        close(output[0]);
        close(output[1]);
        execl("/usr/bin/ssh", "ssh", "-T", "-oBatchMode=yes", "-oConnectTimeout=8",
              "-oServerAliveInterval=5", "-oServerAliveCountMax=2", "--", host,
              command, (char *)NULL);
        perror("ssh");
        _exit(1);
    }
    close(upload[0]);
    close(output[1]);
    if (child < 0) {
        close(upload[1]);
        close(output[0]);
    }
    *input = output[0];
    *control = upload[1];
    return child;
}

static int write_all(int fd, const unsigned char *data, size_t length)
{
    while (length && !stopping) {
        ssize_t n = write(fd, data, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        data += n;
        length -= (size_t)n;
    }
    return length ? -1 : 0;
}

static int send_request(int fd, const uuid_t id, unsigned char operation)
{
    unsigned char request[sizeof(uuid_t) + 1];
    memcpy(request, id, sizeof(uuid_t));
    request[sizeof(uuid_t)] = operation;
    ssize_t sent = write(fd, request, sizeof(request));
    close(fd);
    return sent == sizeof(request) ? 0 : 1;
}

static int copy_capture(const char *local, const char *host, const uuid_t id)
{
    char name[2 * sizeof(uuid_t) + 1];
    for (size_t i = 0; i < sizeof(uuid_t); i++) snprintf(name + 2 * i, 3, "%02x", id[i]);
    const char *hostname = strrchr(host, '@');
    hostname = hostname ? hostname + 1 : host;
    int bracket = strchr(hostname, ':') && *hostname != '[';
    char *destination;
    if (asprintf(&destination, "%.*s%s%s%s:audio-relay-%s.upload", (int)(hostname - host),
                 host, bracket ? "[" : "", hostname, bracket ? "]" : "", name) < 0) return 1;
    pid_t child = fork();
    if (child == 0) {
        execl("/usr/bin/scp", "scp", "-q", "-oBatchMode=yes", "-oConnectTimeout=8",
              "-oServerAliveInterval=5", "-oServerAliveCountMax=2", "--", local, destination, (char *)NULL);
        perror("scp");
        _exit(1);
    }
    free(destination);
    if (child < 0) return 1;
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) return 1;
        if (stopping) kill(child, SIGTERM);
    }
    return !WIFEXITED(status) || WEXITSTATUS(status) != 0;
}

static int upload_capture(const char *host, const uuid_t id)
{
    unsigned long size;
    const unsigned char *payload = getsectiondata(&_mh_execute_header, "__DATA", "__capture", &size);
    if (!payload || !size) return 1;
    char local[] = "/tmp/audio-relay.XXXXXX";
    int fd = mkstemp(local);
    if (fd < 0) return 1;
    int result = write_all(fd, payload, size);
    close(fd);
    if (!result) result = stopping || copy_capture(local, host, id);
    unlink(local);
    return result;
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int close_connection(pid_t child, int fd, int timeout_ms)
{
    int64_t deadline = monotonic_ms() + timeout_ms;
    int status, ended = 0;
    while (monotonic_ms() < deadline) {
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) {
            close(fd);
            return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
        }
        struct pollfd output = { .fd = ended ? -1 : fd, .events = POLLIN };
        if (poll(&output, 1, 100) > 0) {
            unsigned char discard[4096];
            ended = read(fd, discard, sizeof(discard)) == 0;
        }
    }
    close(fd);
    kill(child, SIGTERM);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    return 1;
}

static int stop_capture(const char *host, const uuid_t id)
{
    int fd, control;
    pid_t child = connect_host(host, &fd, &control);
    if (child < 0) return 1;
    int sent = send_request(control, id, 0);
    return close_connection(child, fd, 15000) || sent;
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

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        puts("audio-relay 0.1.0");
        return 0;
    }
    int help = argc == 2 && strcmp(argv[1], "--help") == 0;
    if (argc != 2 || !argv[1][0] || argv[1][0] == '-') {
        fputs("Usage: audio-relay <ssh-host> | --help | --version\n"
              "Play a Windows host's system audio on this Mac. Press Ctrl-C to stop.\n",
              help ? stdout : stderr);
        return help ? 0 : 2;
    }
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    sigemptyset(&ignore.sa_mask);
    sigaction(SIGPIPE, &ignore, NULL);
    uuid_t session;
    uuid_generate_random(session);
    const char *host = argv[1];
    int uploaded = upload_capture(host, session) == 0;
    int fd = -1, control;
    pid_t child = uploaded && !stopping ? connect_host(host, &fd, &control) : -1;
    int started = child > 0 && send_request(control, session, 1) == 0;
    player p = {0};
    int result = 1;
    if (!uploaded) {
        if (!stopping) fputs("Could not upload the Windows capture helper.\n", stderr);
    } else if (!started) {
        if (!stopping) fputs("Could not start the Windows capture helper.\n", stderr);
    } else if (read_header(fd) == 0 && audio_start(&p.a, ma_device_type_playback, on_play, &p) == 0) {
        fprintf(stderr, "Connected. Press Ctrl-C to stop.\n");
        result = receive_pcm(fd, &p);
        audio_close(&p.a);
        fprintf(stderr, "Played %llu frames; peak %d/32768.\n",
                (unsigned long long)p.played, p.peak);
    }
    int cleanup = stop_capture(host, session);
    if (child > 0) {
        close_connection(child, fd, 5000);
        if (cleanup) cleanup = stop_capture(host, session);
    }
    if (cleanup) fputs("Windows capture cleanup was not confirmed.\n", stderr);
    return stopping ? cleanup : result;
}

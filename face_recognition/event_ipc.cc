/*
 * event_ipc.cc - File-based IPC from face_recognition to event_control
 *
 * Writes events to /sharefs/face_event_queue.csv in append mode.
 * Each event is a CSV line: seq,name,result,action,score
 *
 * seq is a monotonically increasing counter (initialized from gettimeofday).
 */

#include "event_ipc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/time.h>

#define EVENT_QUEUE_FILE "/sharefs/face_event_queue.csv"

static long long g_seq = 0;

int event_ipc_init(void)
{
    /* Initialize seq from gettimeofday to avoid conflict with event_control's last_seq */
    struct timeval tv;
    gettimeofday(&tv, NULL);
    g_seq = (long long)(tv.tv_sec % 100000) * 1000;
    printf("[IPC] event_ipc initialized, seq start from %lld\n", g_seq);
    return 0;
}

int event_ipc_send(const char *name,
                   const char *result,
                   const char *action,
                   float score)
{
    if (!name || !result || !action) {
        printf("[IPC] send failed: invalid parameters\n");
        return -1;
    }

    g_seq++;

    char line[512];
    int len = snprintf(line, sizeof(line), "%lld,%s,%s,%s,%.2f\n",
                       g_seq, name, result, action, score);
    if (len <= 0 || len >= (int)sizeof(line)) {
        printf("[IPC] send failed: line too long or format error\n");
        return -1;
    }

    int fd = open(EVENT_QUEUE_FILE, O_WRONLY | O_APPEND | O_CREAT, 0666);
    if (fd < 0) {
        perror("[IPC] open queue file failed");
        return -1;
    }

    ssize_t written = write(fd, line, len);
    if (written != len) {
        perror("[IPC] write queue file failed");
        close(fd);
        return -1;
    }

    fsync(fd);
    close(fd);

    printf("[IPC] send event: seq=%lld name=%s result=%s action=%s score=%.2f\n",
           g_seq, name, result, action, score);
    return 0;
}

void event_ipc_close(void)
{
    printf("[IPC] event_ipc closed\n");
}

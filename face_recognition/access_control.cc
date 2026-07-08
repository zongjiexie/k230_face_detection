#include "access_control.h"
#include "event_ipc.h"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cstdlib>
#include <sys/time.h>

#define FACE_SCORE_THRESHOLD 75.0f
#define EVENT_INTERVAL_SEC 3

static long long access_get_time_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static void open_door(const char *name, float score)
{
    printf("\n========== ACCESS GRANTED ==========\n");
    printf("User: %s\n", name);
    printf("Score: %.2f\n", score);
    printf("Door: OPEN (via IPC)\n");
    printf("====================================\n\n");

    int ret = event_ipc_send(name, "KNOWN", "OPEN_DOOR", score);
    if (ret != 0) {
        printf("[ACCESS] Failed to send OPEN_DOOR event via IPC\n");
    }
}

static void stranger_alarm(float score)
{
    printf("\n!!!!!!!!!! STRANGER ALARM !!!!!!!!!!\n");
    printf("User: UNKNOWN\n");
    printf("Score: %.2f\n", score);
    printf("Door: CLOSED\n");
    printf("Alarm: ON (via IPC)\n");
    printf("====================================\n\n");

    int ret = event_ipc_send("UNKNOWN", "UNKNOWN", "ALARM", score);
    if (ret != 0) {
        printf("[ACCESS] Failed to send ALARM event via IPC\n");
    }
}

void access_control_poll(void)
{
    /* 4-second auto-close is now handled by event_control.elf */
    /* This function is kept for API compatibility, no-op here */
}

void access_control_force_close(void)
{
    /* Door control is now handled by event_control.elf */
    /* This function is kept for API compatibility, no-op here */
}

void process_face_result_limited(const char *name, int known, float score)
{
    static time_t last_time = 0;
    static char last_name[64] = {0};
    static int last_known = -1;

    time_t now = time(nullptr);

    if ((now - last_time) < EVENT_INTERVAL_SEC &&
        last_known == known &&
        strcmp(last_name, name) == 0)
    {
        return;
    }

    last_time = now;
    last_known = known;
    snprintf(last_name, sizeof(last_name), "%s", name);

    if (known && score >= FACE_SCORE_THRESHOLD)
    {
        open_door(name, score);
    }
    else
    {
        stranger_alarm(score);
    }
}

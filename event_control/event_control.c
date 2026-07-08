/*
 * event_control.c - Independent event-controlled GPIO daemon
 *
 * Reads events from /sharefs/face_event_queue.csv
 * Controls GPIO43 (LED) and GPIO27 (Buzzer) via /dev/gpio
 * Writes attendance log to /sharefs/access_log.csv
 *
 * Build: scons --directory=event_control
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>

/* ============================================================
 * GPIO ioctl definitions (self-contained, no kernel header dep)
 * ============================================================ */
#define GPIO_DM_OUTPUT           _IOW('G', 0, int)
#define GPIO_DM_INPUT            _IOW('G', 1, int)
#define GPIO_DM_INPUT_PULL_UP    _IOW('G', 2, int)
#define GPIO_DM_INPUT_PULL_DOWN  _IOW('G', 3, int)
#define GPIO_WRITE_LOW           _IOW('G', 4, int)
#define GPIO_WRITE_HIGH          _IOW('G', 5, int)
#define GPIO_READ_VALUE          _IOW('G', 12, int)

typedef struct kd_pin_mode {
    unsigned short pin;
    unsigned short mode;
} pin_mode_t;

#define LED_PIN     43
#define BUZZER_PIN  27

/* GPIO43: HIGH = LED ON, LOW = LED OFF  */
/* GPIO27: LOW  = BUZZER ON, HIGH = BUZZER OFF */

/* ============================================================
 * Configuration constants
 * ============================================================ */
#define AUTO_CLOSE_MS          4000
#define BUZZER_TOGGLE_MS       300
#define BUZZER_TOTAL_TOGGLES   3
#define ALARM_COOLDOWN_MS      2000
#define POLL_INTERVAL_US       50000   /* 50ms */

#define QUEUE_FILE   "/sharefs/face_event_queue.csv"
#define LOG_FILE     "/sharefs/access_log.csv"
#define TIME_BASE_FILE "/sharefs/time_base.txt"
#define CMD_FILE     "/sharefs/event_control_cmd.txt"

#define MAX_LINE_LEN 256
#define MAX_NAME_LEN 64

/* ============================================================
 * Global state
 * ============================================================ */
static int g_gpio_fd = -1;

/* Time base */
static int g_use_time_base = 0;
static time_t g_time_base_epoch = 0;
static long long g_base_ms = 0;  /* gettimeofday ms when time_base was read */

/* Event queue */
static long g_last_read_offset = 0;  /* start from 0, set to file size at init */
static int g_last_seq = 0;

/* Door state */
static int g_door_is_open = 0;
static long long g_door_close_time_ms = 0;

/* Buzzer state machine */
static int g_beep_active = 0;
static int g_beep_on = 0;
static int g_beep_remaining = 0;
static long long g_beep_next_ms = 0;

/* Alarm rate limiting */
static long long g_last_alarm_ms = 0;

/* ============================================================
 * Helper: current time in ms (monotonic-like via gettimeofday)
 * ============================================================ */
static long long get_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* ============================================================
 * Time base initialization
 * ============================================================ */
static void init_time_base(void)
{
    FILE *fp = fopen(TIME_BASE_FILE, "r");
    if (fp) {
        long long epoch_val = 0;
        if (fscanf(fp, "%lld", &epoch_val) == 1 && epoch_val > 1000000000LL) {
            g_use_time_base = 1;
            g_time_base_epoch = (time_t)epoch_val;
            g_base_ms = get_now_ms();
            printf("[EVENT] Time base loaded from %s: epoch=%lld\n",
                   TIME_BASE_FILE, (long long)epoch_val);
        } else {
            printf("[EVENT] Time base file invalid, using system time\n");
        }
        fclose(fp);
    } else {
        printf("[EVENT] %s not found, using system time\n", TIME_BASE_FILE);
    }
}

/* ============================================================
 * Get current epoch seconds for log timestamp
 * ============================================================ */
static time_t get_log_epoch(void)
{
    if (g_use_time_base) {
        long long elapsed_ms = get_now_ms() - g_base_ms;
        return (time_t)((long long)g_time_base_epoch + elapsed_ms / 1000);
    }
    return time(NULL);
}

/* ============================================================
 * GPIO helpers
 * ============================================================ */
static int gpio_set_output(int fd, unsigned short pin)
{
    pin_mode_t pm;
    pm.pin = pin;
    pm.mode = 0;  /* value field, not used for mode setting */
    return ioctl(fd, GPIO_DM_OUTPUT, &pm);
}

static int gpio_write_pin(int fd, unsigned short pin, int high)
{
    pin_mode_t pm;
    pm.pin = pin;
    pm.mode = (unsigned short)high;
    int cmd = high ? GPIO_WRITE_HIGH : GPIO_WRITE_LOW;
    return ioctl(fd, cmd, &pm);
}

static int gpio_init(void)
{
    g_gpio_fd = open("/dev/gpio", O_RDWR);
    if (g_gpio_fd < 0) {
        perror("[EVENT] Failed to open /dev/gpio");
        return -1;
    }

    /* Set LED pin as output */
    if (gpio_set_output(g_gpio_fd, LED_PIN) < 0) {
        perror("[EVENT] Failed to set LED pin mode");
        close(g_gpio_fd);
        g_gpio_fd = -1;
        return -1;
    }

    /* Set Buzzer pin as output */
    if (gpio_set_output(g_gpio_fd, BUZZER_PIN) < 0) {
        perror("[EVENT] Failed to set Buzzer pin mode");
        close(g_gpio_fd);
        g_gpio_fd = -1;
        return -1;
    }

    /* Default state: LED off, Buzzer off */
    gpio_write_pin(g_gpio_fd, LED_PIN, 0);     /* LOW = LED OFF */
    gpio_write_pin(g_gpio_fd, BUZZER_PIN, 1);  /* HIGH = BUZZER OFF */

    printf("[EVENT] GPIO initialized: LED=%d, BUZZER=%d\n", LED_PIN, BUZZER_PIN);
    return 0;
}

static void gpio_led_on(void)
{
    if (g_gpio_fd >= 0) {
        gpio_write_pin(g_gpio_fd, LED_PIN, 1); /* HIGH = LED ON */
    }
}

static void gpio_led_off(void)
{
    if (g_gpio_fd >= 0) {
        gpio_write_pin(g_gpio_fd, LED_PIN, 0); /* LOW = LED OFF */
    }
}

static void gpio_buzzer_on(void)
{
    if (g_gpio_fd >= 0) {
        gpio_write_pin(g_gpio_fd, BUZZER_PIN, 0); /* LOW = BUZZER ON */
    }
}

static void gpio_buzzer_off(void)
{
    if (g_gpio_fd >= 0) {
        gpio_write_pin(g_gpio_fd, BUZZER_PIN, 1); /* HIGH = BUZZER OFF */
    }
}

/* ============================================================
 * Log writing
 * ============================================================ */
static void write_access_log(const char *name, const char *result,
                              const char *action, float score)
{
    time_t epoch = get_log_epoch();
    struct tm tm_buf;
    char time_str[32];

    if (localtime_r(&epoch, &tm_buf)) {
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);
    } else {
        snprintf(time_str, sizeof(time_str), "1970-01-01 00:00:00");
    }

    FILE *fp = fopen(LOG_FILE, "a");
    if (fp) {
        fprintf(fp, "%s,%s,%s,%s,%.2f\n", time_str, name, result, action, score);
        fclose(fp);
    } else {
        printf("[EVENT] Failed to open %s for writing\n", LOG_FILE);
    }
}

/* ============================================================
 * Event parsing
 * ============================================================ */
typedef struct {
    int seq;
    char name[MAX_NAME_LEN];
    char result[MAX_NAME_LEN];
    char action[MAX_NAME_LEN];
    float score;
} Event;

/* Parse one CSV line: seq,name,result,action,score */
static int parse_event(const char *line, Event *evt)
{
    /* Skip empty lines */
    if (!line || line[0] == '\n' || line[0] == '\r' || line[0] == '\0')
        return -1;

    int n = sscanf(line, "%d,%63[^,],%63[^,],%63[^,],%f",
                   &evt->seq, evt->name, evt->result, evt->action, &evt->score);
    if (n < 5)
        return -1;

    /* Clean up trailing whitespace/newline from action field */
    size_t len = strlen(evt->action);
    while (len > 0 && (evt->action[len-1] == '\n' || evt->action[len-1] == '\r' ||
                       evt->action[len-1] == ' ')) {
        evt->action[--len] = '\0';
    }

    return 0;
}

/* Read new events from queue file starting at *offset */
static int read_events(Event *events, int max_events, long *offset)
{
    FILE *fp = fopen(QUEUE_FILE, "r");
    if (!fp) {
        /* File doesn't exist yet, not an error */
        return 0;
    }

    /* Seek to last read position */
    if (fseek(fp, *offset, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }

    char line[MAX_LINE_LEN];
    int count = 0;

    while (count < max_events && fgets(line, sizeof(line), fp)) {
        /* Check if line is complete (ends with newline or is last line of file) */
        size_t len = strlen(line);
        if (len == 0) continue;

        /* If line doesn't end with newline and we're not at EOF,
           it's an incomplete line - put it back */
        if (line[len-1] != '\n' && line[len-1] != '\r') {
            /* Check if more data available */
            int c = fgetc(fp);
            if (c != EOF) {
                /* More data coming, this line is incomplete */
                ungetc(c, fp);
                /* Don't process this incomplete line, keep offset before it */
                break;
            }
            /* EOF, process the last line even without newline */
        }

        /* Update offset to current position */
        *offset = ftell(fp);

        Event evt;
        if (parse_event(line, &evt) == 0) {
            events[count++] = evt;
        }
    }

    fclose(fp);
    return count;
}

/* ============================================================
 * Exit mechanism
 * ============================================================ */
static int check_exit_cmd(void)
{
    if (access(CMD_FILE, F_OK) != 0)
        return 0;

    FILE *fp = fopen(CMD_FILE, "r");
    if (!fp)
        return 0;

    char buf[16] = {0};
    int n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);

    if (n <= 0)
        return 0;

    /* Check for q or Q */
    for (int i = 0; i < n; i++) {
        if (buf[i] == 'q' || buf[i] == 'Q') {
            return 1;
        }
    }
    return 0;
}

/* ============================================================
 * Main
 * ============================================================ */
int main(int argc, char *argv[])
{
    printf("[EVENT] event_control starting...\n");

    /* Initialize time base */
    init_time_base();

    /* Initialize GPIO */
    if (gpio_init() < 0) {
        fprintf(stderr, "[EVENT] GPIO init failed, exiting\n");
        return 1;
    }

    /* Initialize last_read_offset to current file size (ignore old events) */
    struct stat st;
    if (stat(QUEUE_FILE, &st) == 0) {
        g_last_read_offset = st.st_size;
        printf("[EVENT] Queue file exists, size=%ld, starting from end\n",
               (long)st.st_size);
    } else {
        g_last_read_offset = 0;
        printf("[EVENT] Queue file not found yet, starting from 0\n");
    }

    printf("[EVENT] event_control ready. Waiting for events...\n");

    Event events[8];
    long long now_ms = get_now_ms();

    while (1) {
        usleep(POLL_INTERVAL_US);
        now_ms = get_now_ms();

        /* ---- 1. Read new events ---- */
        long new_offset = g_last_read_offset;
        int n = read_events(events, 8, &new_offset);

        for (int i = 0; i < n; i++) {
            Event *evt = &events[i];

            /* Dedup: skip already processed */
            if (evt->seq <= g_last_seq) {
                continue;
            }
            g_last_seq = evt->seq;

            if (strcmp(evt->action, "OPEN_DOOR") == 0) {
                /* ---- OPEN_DOOR event ---- */
                gpio_led_on();
                gpio_buzzer_off();

                write_access_log(evt->name, "KNOWN", "OPEN_DOOR", evt->score);

                g_door_is_open = 1;
                g_door_close_time_ms = now_ms + AUTO_CLOSE_MS;

                /* Cancel any ongoing alarm */
                g_beep_active = 0;
                gpio_buzzer_off();

                printf("[EVENT] ACCESS GRANTED name=%s score=%.2f\n",
                       evt->name, evt->score);
            }
            else if (strcmp(evt->action, "ALARM") == 0) {
                /* ---- ALARM event ---- */
                if (now_ms - g_last_alarm_ms >= ALARM_COOLDOWN_MS) {
                    gpio_led_off();
                    g_door_is_open = 0;

                    /* Start buzzer state machine */
                    g_beep_active = 1;
                    g_beep_on = 1;
                    g_beep_remaining = BUZZER_TOTAL_TOGGLES;
                    g_beep_next_ms = now_ms + BUZZER_TOGGLE_MS;
                    gpio_buzzer_on();

                    write_access_log(evt->name, "UNKNOWN", "ALARM", evt->score);
                    g_last_alarm_ms = now_ms;

                    printf("[EVENT] STRANGER ALARM, BUZZER BEEP\n");
                }
            }
        }
        g_last_read_offset = new_offset;

        /* ---- 2. Buzzer state machine ---- */
        if (g_beep_active && now_ms >= g_beep_next_ms) {
            g_beep_on = !g_beep_on;
            if (g_beep_on) {
                gpio_buzzer_on();
                g_beep_remaining--;
            } else {
                gpio_buzzer_off();
            }
            g_beep_next_ms = now_ms + BUZZER_TOGGLE_MS;

            if (g_beep_remaining <= 0 && !g_beep_on) {
                g_beep_active = 0;
                printf("[EVENT] Buzzer alarm finished\n");
            }
        }

        /* ---- 3. Auto-close door ---- */
        if (g_door_is_open && now_ms >= g_door_close_time_ms) {
            gpio_led_off();
            g_door_is_open = 0;
            printf("[EVENT] Door auto closed, LED OFF\n");
        }

        /* ---- 4. Exit check ---- */
        if (check_exit_cmd()) {
            gpio_led_off();
            gpio_buzzer_off();
            if (g_gpio_fd >= 0) {
                close(g_gpio_fd);
                g_gpio_fd = -1;
            }
            printf("[EVENT] event_control exited\n");
            break;
        }
    }

    return 0;
}
